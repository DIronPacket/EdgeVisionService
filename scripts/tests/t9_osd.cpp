// ============================================================
// T9 验收：OsdNode 的配置解析 / 校验（纯 JSON → 结构体）
//
// 覆盖：
//   1. 段级：空串 / 非法 JSON / 缺 osd 段 / 默认值 / 非法 enable / 空 src_slot
//   2. font / engine：字号越界、blend 枚举、rga_pip 类型
//   3. 元素通用：非数组、非对象、缺 type、未知 type、超过 64 个上限
//   4. 五类元素各自的必填字段与边界（text / box / crosshair / track / pip）
//   5. 颜色换算：#RRGGBB 与 [r,g,b] / [r,g,b,a] → BT.601 有限范围 YUV
//   6. 节点行为：set_data 拒绝后关闭并透传、enable=false 元素被过滤、
//      create() 拼出节点名、NodeFactory 注册了 "osd"
//   7. 像素基元（S2）：pre::FrameDrawer 的 draw_box / blit —— 断言落到具体像素值
//      （Y+色度都写、空心/实心/粗边框、越界裁剪、alpha 0/128/255、MASK8 最近邻放大、
//        RGBA→YUV、BGR888 / YUV420P 分支、非法输入、320x180 填充耗时冒烟）
//   8. 节点接线（S4）：draw_once() —— enable=false 帧字节不变、box/crosshair/track 上色、
//      pip 1:1 逐像素一致、pip 源越界不改帧、非 NV12 返回 false、缺字体只跳文字
//   9. 参数对象（S6）：热更（整节点 / 单元素 / 颜色 / patch 追加删除）、非法 patch
//      原子回滚、关机回写 config（段内新值 / 注释保留 / 其它段不动 / 无 .tmp / 往返一致）、
//      绘制线程与热更线程并发
//
// 不碰硬件、不起线程、不需要字体文件。运行：./scripts/tests/run_t9_osd.sh
// 记录见 docs/history/TESTLOG.md（L2 · T9）。
// ============================================================

#include <atomic>
#include <chrono>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include "frame_drawer.h"
#include "module_osd.h"
#include "node_factory.h"
#include "osd_ai_draw.h" // O 段（M2-2）：AI 元素的两个纯函数直接单测

namespace
{

int g_fail = 0;

void Check(bool ok, const std::string &what)
{
  std::cout << (ok ? "[PASS] " : "[FAIL] ") << what << std::endl;
  if (!ok)
    ++g_fail;
}

// 断言「解析失败，且错误信息里带某个片段」：只判 false 不够，还得确认是被预期的
// 那条规则挡下的（否则把"别的 bug"当成"校验生效"）。
void CheckReject(const std::string &config, const std::string &keyword,
                 const std::string &what)
{
  OsdConfig cfg;
  std::string err;
  const bool ok = OsdNode::ParseConfig(config, cfg, err);
  const bool hit = (!ok) && (err.find(keyword) != std::string::npos);
  Check(hit, what + "（err=\"" + err + "\"）");
}

void CheckAccept(const std::string &config, const std::string &what)
{
  OsdConfig cfg;
  std::string err;
  const bool ok = OsdNode::ParseConfig(config, cfg, err);
  Check(ok, what + (ok ? std::string() : ("（err=\"" + err + "\"）")));
}

std::string Osd(const std::string &inner) { return std::string("{\"osd\":") + inner + "}"; }

int Diff(int a, int b) { return (a > b) ? (a - b) : (b - a); }

// set_data() 收 const char*；K 段用 std::string 拼 JSON，这里包一层，
// 免得每处都写 .c_str()（生命周期：json 是调用方的局部量，set_data 内部会解析并复制）
void Apply(OsdNode &node, const std::string &json) { node.set_data(json.c_str()); }

// ============================================================
// S2 像素基元用的小工具
//
// 为什么要自己拿 vector 当帧内存：FrameDrawer 的契约是"只往已有内存里写"，
// 所以测试既不用 MPP（板端才行）也不用内存池，栈上 vector + BindMemory 就是
// 一个合法的 FrameBuffer 视图 —— 顺带证明这条契约真的不依赖池。
// capacity 字段在 BindMemory 里恒为 w*h*3，所以缓冲一律按 w*h*3 开。
// ============================================================
struct TestFrame
{
  std::vector<uint8_t> buf;
  FrameBuffer fb;

  TestFrame(int w, int h, PixelFormat fmt, uint8_t y_fill, uint8_t uv_fill)
  {
    buf.assign(static_cast<size_t>(w) * h * 3, 0);
    fb.BindMemory(buf.data(), w, h, fmt);

    const size_t y_size = static_cast<size_t>(fb.stride[0]) * h;
    for (size_t i = 0; i < y_size; ++i)
      fb.data[0][i] = y_fill;

    if (fmt == PixelFormat::FMT_BGR888)
      return; // 单平面，没有色度

    if (fmt == PixelFormat::FMT_NV12)
    {
      const size_t uv_size = static_cast<size_t>(fb.stride[1]) * (h / 2);
      for (size_t i = 0; i < uv_size; ++i)
        fb.data[1][i] = uv_fill;
      return;
    }

    for (int p = 1; p < 3 && fb.data[p]; ++p)
    {
      const size_t size = static_cast<size_t>(fb.stride[p]) *
                          ((fmt == PixelFormat::FMT_YUV422) ? h : (h / 2));
      for (size_t i = 0; i < size; ++i)
        fb.data[p][i] = uv_fill;
    }
  }

  uint8_t Y(int x, int y) const { return fb.data[0][static_cast<size_t>(y) * fb.stride[0] + x]; }

  // 该点对应的 U/V 采样值
  //   NV12   ：UV 交错在 data[1]（U 在偶字节、V 在奇字节），**data[2] 为 nullptr**
  //   YUV420P：data[1]=U、data[2]=V，2x2 共享
  //   YUV422 ：data[1]=U、data[2]=V，2x1 共享
  int ChromaIndex(int x, int y) const
  {
    const int cy = (fb.fmt == PixelFormat::FMT_YUV422) ? y : (y / 2);
    const int cx = (fb.fmt == PixelFormat::FMT_NV12) ? (x & ~1) : (x / 2);
    return cy * fb.stride[1] + cx;
  }
  uint8_t U(int x, int y) const { return fb.data[1][ChromaIndex(x, y)]; }
  uint8_t V(int x, int y) const
  {
    if (fb.fmt == PixelFormat::FMT_NV12)
      return fb.data[1][ChromaIndex(x, y) + 1];
    return fb.data[2][ChromaIndex(x, y)];
  }

  // BGR888 的第 c 个通道（0=B 1=G 2=R）
  uint8_t Bgr(int x, int y, int c) const
  {
    return fb.data[0][static_cast<size_t>(y) * fb.stride[0] +
                      static_cast<size_t>(x) * 3 + c];
  }
};

// ============================================================
// S5（PiP 的 RGA 通路）用的工具
//
// 为什么非要真 DRM 缓冲：RGA 走 dma-buf（wrapbuffer_fd），BindMemory 的视图
// fd() == -1，永远进不了硬件分支。所以这里用 FrameBuffer::Allocate（rk3588 上
// 落到 MPP DRM，非 MPP 平台是堆内存 → fd 仍为 -1，测试会打印 SKIP 而不是 FAIL）。
// ============================================================
bool AllocDrmFrame(FrameBuffer &fb, int w, int h)
{
  if (!fb.Allocate(w, h, PixelFormat::FMT_NV12, 1))
    return false;
  return fb.fd() >= 0;
}

// 在两个不同缓冲上写同一份图案（含 stride 里的填充字节）：
// L5 要整块 memcmp 比较两个后端的结果，初始内容必须逐字节相同，
// 只写有效区域会把两边的 padding 垃圾字节也拿来比。
void FillPattern(FrameBuffer &fb)
{
  for (int y = 0; y < fb.height; ++y)
    for (int x = 0; x < fb.stride[0]; ++x)
      fb.data[0][static_cast<size_t>(y) * fb.stride[0] + x] =
          static_cast<uint8_t>((x * 3 + y * 5) & 0xFF);
  for (int y = 0; y < fb.height / 2; ++y)
    for (int x = 0; x < fb.stride[1]; ++x)
      fb.data[1][static_cast<size_t>(y) * fb.stride[1] + x] =
          static_cast<uint8_t>(64 + ((x * 2 + y) & 0x7F));
}

} // namespace

int main()
{
  std::cout << "===== A. 段级校验 =====" << std::endl;
  CheckReject("", "配置字符串为空", "空配置串被拒");
  CheckReject("{", "JSON 解析失败", "非法 JSON 被拒");
  CheckReject("{\"push\":{\"enable\":true}}", "没有 osd 段", "缺 osd 段被拒");
  CheckReject("{\"osd\":1}", "没有 osd 段", "osd 不是对象被拒");

  // 空段：合法，但默认关闭（不加 osd 段时链路行为不变）
  {
    OsdConfig cfg;
    std::string err;
    const bool ok = OsdNode::ParseConfig(Osd("{}"), cfg, err);
    Check(ok, "{\"osd\":{}} 合法");
    Check(!cfg.enable, "默认 enable=false（不配置就不画）");
    Check(cfg.src_slot == "nv12", "默认 src_slot=nv12");
    Check(cfg.elements.empty(), "默认元素为空");
    Check(cfg.engine.blend == "auto", "默认 engine.blend=auto");
    Check(cfg.engine.rga_pip, "默认 engine.rga_pip=true");
    Check(cfg.font.size == 24, "默认 font.size=24");
  }

  {
    OsdConfig cfg;
    std::string err;
    const bool ok =
        OsdNode::ParseConfig(Osd("{\"enable\":true,\"src_slot\":\"vpss_out\"}"), cfg, err);
    Check(ok, "enable + 自定义 src_slot 合法");
    Check(cfg.enable, "enable=true 生效");
    Check(cfg.src_slot == "vpss_out", "src_slot 覆盖生效");
  }

  CheckReject(Osd("{\"enable\":\"yes\"}"), "enable", "enable 非 bool 被拒");
  CheckReject(Osd("{\"src_slot\":\"\"}"), "src_slot", "src_slot 空串被拒");
  CheckReject(Osd("{\"src_slot\":1}"), "src_slot", "src_slot 非字符串被拒");

  std::cout << "\n===== B. font / engine =====" << std::endl;
  CheckReject(Osd("{\"font\":{\"size\":4}}"), "font.size", "字号过小被拒");
  CheckReject(Osd("{\"font\":{\"size\":300}}"), "font.size", "字号过大被拒");
  CheckReject(Osd("{\"font\":[]}"), "font", "font 非对象被拒");

  {
    OsdConfig cfg;
    std::string err;
    const bool ok = OsdNode::ParseConfig(
        Osd("{\"font\":{\"path\":\"/tmp/a.ttf\",\"size\":32,"
            "\"bitmap_path\":\"/tmp/a.evsfont\"}}"),
        cfg, err);
    Check(ok, "font 三项合法");
    Check(cfg.font.path == "/tmp/a.ttf", "font.path 生效");
    Check(cfg.font.size == 32, "font.size 生效");
    Check(cfg.font.bitmap_path == "/tmp/a.evsfont", "font.bitmap_path 生效");
  }

  CheckReject(Osd("{\"engine\":{\"blend\":\"gpu\"}}"), "blend", "blend 枚举外取值被拒");
  CheckReject(Osd("{\"engine\":{\"rga_pip\":\"yes\"}}"), "rga_pip", "rga_pip 非 bool 被拒");
  CheckReject(Osd("{\"engine\":{}} {\"x\":1}"), "JSON 解析失败", "两个 JSON 拼接被拒");

  {
    OsdConfig cfg;
    std::string err;
    const bool ok =
        OsdNode::ParseConfig(Osd("{\"engine\":{\"blend\":\"cpu\",\"rga_pip\":false}}"),
                             cfg, err);
    Check(ok, "blend=cpu + rga_pip=false 合法");
    Check(cfg.engine.blend == "cpu" && !cfg.engine.rga_pip, "engine 两项生效");
  }

  std::cout << "\n===== C. 元素通用校验 =====" << std::endl;
  CheckReject(Osd("{\"elements\":{}}"), "elements", "elements 非数组被拒");
  CheckReject(Osd("{\"elements\":[1]}"), "必须是对象", "元素非对象被拒");
  CheckReject(Osd("{\"elements\":[{\"text\":\"a\"}]}"), "type", "缺 type 被拒");
  CheckReject(Osd("{\"elements\":[{\"type\":\"line\"}]}"), "未知类型", "未知 type 被拒");
  CheckReject(Osd("{\"elements\":[{\"type\":\"box\",\"rect\":[0,0,10,10],"
                  "\"enable\":1}]}"),
              "enable", "元素 enable 非 bool 被拒");
  CheckReject(Osd("{\"elements\":[{\"type\":\"box\",\"rect\":[0,0,10,10],"
                  "\"alpha\":300}]}"),
              "alpha", "元素 alpha 超 255 被拒");

  // 最小合法元素（对照组：上面那些是被拒的写法，这里必须通过）
  {
    OsdConfig cfg;
    std::string err;
    Check(OsdNode::ParseConfig(Osd("{\"elements\":[{\"type\":\"box\",\"rect\":[0,0,10,10]}]}"),
                               cfg, err),
          "最小合法 box 元素通过");
  }

  // 元素上限：65 个合法 box → 被拒（kMaxElements = 64）
  {
    std::string many = "{\"elements\":[";
    for (int i = 0; i < 65; ++i)
    {
      if (i)
        many += ",";
      many += "{\"type\":\"box\",\"rect\":[0,0,4,4]}";
    }
    many += "]}";
    CheckReject(Osd(many), "超过上限", "元素个数超过 64 被拒");
  }

  std::cout << "\n===== D. text =====" << std::endl;
  {
    OsdConfig cfg;
    std::string err;
    const bool ok = OsdNode::ParseConfig(
        Osd("{\"elements\":[{\"type\":\"text\",\"text\":\"CAM0 2026-12-02\","
            "\"x\":16,\"y\":8}]}"),
        cfg, err);
    Check(ok, "普通 text 元素通过");
    Check(cfg.elements.size() == 1 && cfg.elements[0].type == OsdElementType::TEXT,
          "type 解析为 TEXT");
    Check(cfg.elements[0].text == "CAM0 2026-12-02", "文本内容保留");
    Check(cfg.elements[0].rect.x == 16 && cfg.elements[0].rect.y == 8, "(x,y) 生效");
    Check(cfg.elements[0].alpha == 255, "默认 alpha=255");
    Check(cfg.elements[0].scale == 1, "默认 scale=1");
    Check(!cfg.elements[0].draw_bg, "默认不铺底块");
    // 默认前景色 = 白：BT.601 有限范围 (235,128,128)
    const pre::YuvColor def = cfg.elements[0].color;
    Check(Diff(def.y, 235) <= 1 && Diff(def.u, 128) <= 1 && Diff(def.v, 128) <= 1,
          "默认前景色为白色 (235,128,128)");
  }

  CheckReject(Osd("{\"elements\":[{\"type\":\"text\",\"x\":1}]}"), "text",
              "text 缺 text 被拒");
  CheckReject(Osd("{\"elements\":[{\"type\":\"text\",\"text\":\"\"}]}"), "text",
              "text 空串被拒");
  CheckReject(Osd("{\"elements\":[{\"type\":\"text\",\"text\":\"a\",\"x\":-1}]}"), "x",
              "x 负数被拒");
  CheckReject(Osd("{\"elements\":[{\"type\":\"text\",\"text\":\"a\",\"scale\":0}]}"),
              "scale", "scale=0 被拒");
  CheckReject(Osd("{\"elements\":[{\"type\":\"text\",\"text\":\"a\",\"bg\":\"yes\"}]}"),
              "bg", "bg 非 bool 被拒");

  // 颜色换算：红 = (82, 90, 240)，绿 = (145, 54, 34)（BT.601 有限范围）
  {
    OsdConfig cfg;
    std::string err;
    OsdNode::ParseConfig(
        Osd("{\"elements\":[{\"type\":\"text\",\"text\":\"r\",\"color\":\"#FF0000\"},"
            "{\"type\":\"text\",\"text\":\"g\",\"color\":[0,255,0]},"
            "{\"type\":\"text\",\"text\":\"w\",\"color\":\"#FFFFFF\"}]}"),
        cfg, err);
    Check(cfg.elements.size() == 3, "三个颜色用例都解析成功");
    const pre::YuvColor red = cfg.elements[0].color;
    Check(Diff(red.y, 82) <= 1 && Diff(red.u, 90) <= 1 && Diff(red.v, 240) <= 1,
          "#FF0000 → (82,90,240)");
    const pre::YuvColor green = cfg.elements[1].color;
    Check(Diff(green.y, 145) <= 1 && Diff(green.u, 54) <= 1 && Diff(green.v, 34) <= 1,
          "[0,255,0] → (145,54,34)");
    const pre::YuvColor white = cfg.elements[2].color;
    Check(Diff(white.y, 235) <= 1 && Diff(white.u, 128) <= 1 && Diff(white.v, 128) <= 1,
          "#FFFFFF → (235,128,128)");
  }

  // 颜色第四分量当 alpha 用（[r,g,b,a]）
  {
    OsdConfig cfg;
    std::string err;
    const bool ok = OsdNode::ParseConfig(
        Osd("{\"elements\":[{\"type\":\"text\",\"text\":\"a\","
            "\"color\":[255,255,255,96],\"bg\":true,\"bg_alpha\":128,"
            "\"bg_color\":\"#000000\"}]}"),
        cfg, err);
    Check(ok, "[r,g,b,a] 颜色 + 底块配置通过");
    Check(cfg.elements[0].alpha == 96, "颜色第四分量写入 alpha");
    Check(cfg.elements[0].draw_bg, "bg=true 生效");
    Check(cfg.elements[0].bg_alpha == 128, "bg_alpha 生效");
  }

  CheckReject(Osd("{\"elements\":[{\"type\":\"text\",\"text\":\"a\","
                  "\"color\":\"FF0000\"}]}"),
              "颜色", "颜色串缺 # 被拒");
  CheckReject(Osd("{\"elements\":[{\"type\":\"text\",\"text\":\"a\","
                  "\"color\":[0,0,300]}]}"),
              "颜色分量", "颜色分量越界被拒");
  CheckReject(Osd("{\"elements\":[{\"type\":\"text\",\"text\":\"a\","
                  "\"color\":[0,0]}]}"),
              "颜色数组", "颜色数组长度非法被拒");



  std::cout << "\n===== E. box =====" << std::endl;
  {
    OsdConfig cfg;
    std::string err;
    const bool ok = OsdNode::ParseConfig(
        Osd("{\"elements\":[{\"type\":\"box\",\"rect\":[100,120,200,80],"
            "\"color\":\"#00FF00\",\"thickness\":3}]}"),
        cfg, err);
    Check(ok, "普通 box 通过");
    Check(cfg.elements[0].rect.x == 100 && cfg.elements[0].rect.y == 120 &&
              cfg.elements[0].rect.w == 200 && cfg.elements[0].rect.h == 80,
          "rect 四元组生效");
    Check(cfg.elements[0].thickness == 3 && !cfg.elements[0].filled,
          "thickness=3 且默认非实心");
  }

  CheckReject(Osd("{\"elements\":[{\"type\":\"box\"}]}"), "rect", "box 缺 rect 被拒");
  CheckReject(Osd("{\"elements\":[{\"type\":\"box\",\"rect\":[0,0,0,10]}]}"), "宽高",
              "rect 宽 0 被拒");
  CheckReject(Osd("{\"elements\":[{\"type\":\"box\",\"rect\":[0,0,10,10,10]}]}"), "四元",
              "rect 五元数组被拒");
  CheckReject(Osd("{\"elements\":[{\"type\":\"box\",\"rect\":[0,0,10,10],"
                  "\"thickness\":0}]}"),
              "线宽", "空心框线宽 0 被拒");
  CheckReject(Osd("{\"elements\":[{\"type\":\"box\",\"rect\":[0,0,10,10],"
                  "\"thickness\":99}]}"),
              "thickness", "线宽超上限被拒");

  {
    OsdConfig cfg;
    std::string err;
    const bool ok = OsdNode::ParseConfig(
        Osd("{\"elements\":[{\"type\":\"box\",\"rect\":[0,0,10,10],\"filled\":true,"
            "\"thickness\":0,\"alpha\":120}]}"),
        cfg, err);
    Check(ok, "实心块允许 thickness=0");
    Check(cfg.elements[0].filled && cfg.elements[0].alpha == 120,
          "filled=true + alpha=120 生效");
  }

  std::cout << "\n===== F. crosshair =====" << std::endl;
  {
    OsdConfig cfg;
    std::string err;
    const bool ok = OsdNode::ParseConfig(
        Osd("{\"elements\":[{\"type\":\"crosshair\",\"x\":960,\"y\":540}]}"), cfg, err);
    Check(ok, "crosshair 只给 (x,y) 也能通过");
    Check(cfg.elements[0].rect.x == 960 && cfg.elements[0].rect.y == 540,
          "中心点坐标生效");
    Check(cfg.elements[0].size == 40, "默认臂长 40");
  }

  CheckReject(Osd("{\"elements\":[{\"type\":\"crosshair\",\"y\":540}]}"), "x",
              "crosshair 缺 x 被拒");
  CheckReject(Osd("{\"elements\":[{\"type\":\"crosshair\",\"x\":960}]}"), "y",
              "crosshair 缺 y 被拒");
  CheckReject(Osd("{\"elements\":[{\"type\":\"crosshair\",\"x\":1,\"y\":1,"
                  "\"size\":0}]}"),
              "size", "臂长 0 被拒");
  CheckReject(Osd("{\"elements\":[{\"type\":\"crosshair\",\"x\":1,\"y\":1,"
                  "\"thickness\":0}]}"),
              "线宽", "crosshair 线宽 0 被拒");

  std::cout << "\n===== G. track =====" << std::endl;
  {
    OsdConfig cfg;
    std::string err;
    const bool ok = OsdNode::ParseConfig(
        Osd("{\"elements\":[{\"type\":\"track\",\"rect\":[10,20,100,200],"
            "\"label\":\"person 92%\",\"color\":\"#FFFF00\",\"bg\":true}]}"),
        cfg, err);
    Check(ok, "带标签的 track 通过");
    Check(cfg.elements[0].text == "person 92%", "label 写入 text");
    Check(cfg.elements[0].rect.h == 200 && cfg.elements[0].draw_bg, "rect 与 bg 生效");
  }

  {
    OsdConfig cfg;
    std::string err;
    const bool ok = OsdNode::ParseConfig(
        Osd("{\"elements\":[{\"type\":\"track\",\"rect\":[0,0,40,40]}]}"), cfg, err);
    Check(ok && cfg.elements[0].text.empty(), "无 label 的 track 合法（只画框）");
  }

  CheckReject(Osd("{\"elements\":[{\"type\":\"track\"}]}"), "rect", "track 缺 rect 被拒");
  CheckReject(Osd("{\"elements\":[{\"type\":\"track\",\"rect\":[0,0,10,10],"
                  "\"label\":7}]}"),
              "label", "label 非字符串被拒");

  std::cout << "\n===== H. pip =====" << std::endl;
  {
    OsdConfig cfg;
    std::string err;
    const bool ok = OsdNode::ParseConfig(
        Osd("{\"elements\":[{\"type\":\"pip\",\"src_rect\":[0,0,640,360],"
            "\"dst_rect\":[1280,720,640,360],\"border_thickness\":2,"
            "\"border_color\":\"#FFFFFF\"}]}"),
        cfg, err);
    Check(ok, "1:1 PiP 通过");
    Check(cfg.elements[0].src_rect.w == 640 && cfg.elements[0].dst_rect.x == 1280,
          "src/dst 生效");
    Check(cfg.elements[0].border_thickness == 2, "边框宽度生效");
  }

  CheckReject(Osd("{\"elements\":[{\"type\":\"pip\",\"src_rect\":[0,0,640,360],"
                  "\"dst_rect\":[0,0,320,180]}]}"),
              "1:1", "非 1:1 PiP 被拒");
  CheckReject(Osd("{\"elements\":[{\"type\":\"pip\",\"src_rect\":[0,0,64,36]}]}"),
              "src_rect", "缺 dst_rect 被拒");
  CheckReject(Osd("{\"elements\":[{\"type\":\"pip\",\"src_rect\":[0,0,64,36],"
                  "\"dst_rect\":[0,0,64,36],\"border_thickness\":100}]}"),
              "border_thickness", "边框宽度超上限被拒");

  std::cout << "\n===== I. 节点行为 / 工厂注册 =====" << std::endl;
  Check(NodeFactory::getInstance().has_type("osd"), "NodeFactory 已注册 osd");
  {
    std::shared_ptr<PipelineNode> p = NodeFactory::getInstance().create("osd");
    Check(p != nullptr, "NodeFactory::create(\"osd\") 返回对象");
  }

  {
    OsdNode node;
    node.create(3, "osd");
    Check(node.get_full_name() == "osd3", "create(3,\"osd\") → 节点名 osd3");
    Check(!node.is_enabled() && node.element_count() == 0, "未 set_data 时关闭且无元素");

    // 非法配置：不崩、不猜，关掉自己 + 记住原因
    node.set_data("{\"osd\":{\"enable\":true,\"elements\":[{\"type\":\"box\"}]}}");
    Check(!node.is_enabled(), "非法配置 → 节点关闭（透传）");
    Check(node.element_count() == 0, "非法配置 → 元素被清空");
    Check(node.last_error().find("rect") != std::string::npos,
          "last_error 记录具体字段（" + node.last_error() + "）");

    // 合法配置：enable=false 的元素被过滤，只留生效项
    node.set_data(
        "{\"osd\":{\"enable\":true,\"elements\":["
        "{\"type\":\"box\",\"rect\":[0,0,10,10]},"
        "{\"type\":\"box\",\"rect\":[0,0,20,20],\"enable\":false}]}}");
    Check(node.is_enabled(), "合法配置 → 节点启用");
    Check(node.element_count() == 1, "enable=false 的元素被过滤（1/2 生效）");
    Check(node.last_error().empty(), "成功解析后 last_error 被清空");
    Check(node.config().src_slot == "nv12", "config() 可读出 src_slot");
  }

  {
    OsdNode node;
    node.set_data(nullptr);
    Check(!node.is_enabled() && !node.last_error().empty(),
          "set_data(nullptr) → 关闭并记录原因");
  }

  // 全空段：合法但关闭（配置里写了 osd 段却没开时的等价路径）
  {
    OsdNode node;
    node.set_data("{\"osd\":{}}");
    Check(!node.is_enabled() && node.element_count() == 0, "空 osd 段 → 关闭且无元素");
  }

  // ============================================================
  // J. 像素基元（S2）：draw_box / blit 真正落像素
  //
  // 断言都落在「具体像素值」上，而不是"返回值是 OK"——返回值 OK 但没写像素
  // 正是 S1 阶段（诚实桩）的状态，只判返回码会漏掉这种回归。
  // ============================================================
  std::cout << "\n===== J. 像素基元 pre::FrameDrawer（S2） =====" << std::endl;
  {
    pre::FrameDrawer drawer;
    const pre::YuvColor blue(82, 90, 240);    // ≈ RGB #0000FF（BT.601 有限范围）
    const pre::YuvColor white(235, 128, 128); // 纯白

    // J1 实心框：Y 与色度都要写（只写 Y 会得到"灰框"，肉眼能看出来但断言看不出）
    {
      TestFrame f(16, 8, PixelFormat::FMT_NV12, 16, 128);
      pre::BoxStyle box;
      box.rect = pre::Rect(2, 2, 4, 4);
      box.filled = true;
      box.color = blue;
      Check(drawer.draw_box(f.fb, box) == pre::PreStatus::OK, "J1 实心框返回 OK");
      Check(f.Y(2, 2) == 82 && f.Y(5, 5) == 82, "J1 实心框两个对角像素 Y 已写入");
      Check(f.U(2, 2) == 90 && f.V(2, 2) == 240, "J1 对应色度单元同步写入（不是灰框）");
      Check(f.Y(0, 0) == 16 && f.Y(6, 6) == 16, "J1 框外像素未被改动");
    }

    // J2 空心框：只有四边着色，内部保持原值
    {
      TestFrame f(16, 8, PixelFormat::FMT_NV12, 16, 128);
      pre::BoxStyle box;
      box.rect = pre::Rect(2, 1, 6, 4);
      box.thickness = 1;
      box.color = blue;
      Check(drawer.draw_box(f.fb, box) == pre::PreStatus::OK, "J2 空心框返回 OK");
      Check(f.Y(2, 1) == 82 && f.Y(7, 1) == 82, "J2 上边两角着色");
      Check(f.Y(2, 4) == 82 && f.Y(7, 4) == 82, "J2 下边两角着色");
      Check(f.Y(2, 2) == 82 && f.Y(7, 2) == 82, "J2 左右竖边着色");
      Check(f.Y(4, 2) == 16 && f.Y(5, 3) == 16, "J2 内部像素未被填充");
    }

    // J3 线宽 >= 一半时按实心处理（否则四边互相覆盖，画出来像空心块）
    {
      TestFrame f(16, 8, PixelFormat::FMT_NV12, 16, 128);
      pre::BoxStyle box;
      box.rect = pre::Rect(0, 0, 4, 4);
      box.thickness = 3;
      box.color = blue;
      Check(drawer.draw_box(f.fb, box) == pre::PreStatus::OK, "J3 粗边框返回 OK");
      Check(f.Y(1, 1) == 82, "J3 线宽>=一半 → 内部也被填满（退化为实心）");
    }

    // J4 越界裁剪：负坐标不崩，只画落在帧内的部分
    {
      TestFrame f(16, 8, PixelFormat::FMT_NV12, 16, 128);
      pre::BoxStyle box;
      box.rect = pre::Rect(-4, -4, 8, 8);
      box.filled = true;
      box.color = blue;
      Check(drawer.draw_box(f.fb, box) == pre::PreStatus::OK, "J4 负坐标返回 OK（不报错）");
      Check(f.Y(0, 0) == 82 && f.Y(3, 3) == 82, "J4 裁剪后落在帧内的部分被画上");
      Check(f.Y(4, 0) == 16 && f.Y(0, 4) == 16, "J4 帧外部分没有写（也没有越界到别的行）");
    }

    // J5 完全在帧外：成功且一个像素都不写
    {
      TestFrame f(16, 8, PixelFormat::FMT_NV12, 16, 128);
      pre::BoxStyle box;
      box.rect = pre::Rect(100, 100, 10, 10);
      box.filled = true;
      box.color = blue;
      Check(drawer.draw_box(f.fb, box) == pre::PreStatus::OK, "J5 全在帧外返回 OK");
      Check(f.Y(0, 0) == 16 && f.Y(15, 7) == 16, "J5 全在帧外 → 帧内容不变");
    }

    // J6 alpha=0 全透明：不写任何像素
    {
      TestFrame f(16, 8, PixelFormat::FMT_NV12, 16, 128);
      pre::BoxStyle box;
      box.rect = pre::Rect(2, 2, 4, 4);
      box.filled = true;
      box.color = blue;
      box.alpha = 0;
      Check(drawer.draw_box(f.fb, box) == pre::PreStatus::OK, "J6 alpha=0 返回 OK");
      Check(f.Y(3, 3) == 16 && f.U(3, 3) == 128, "J6 alpha=0 → 像素与色度都不变");
    }

    // J7 alpha=128 半透明：整数混合 (fg*128 + bg*127 + 127)/255
    {
      TestFrame f(16, 8, PixelFormat::FMT_NV12, 16, 128);
      pre::BoxStyle box;
      box.rect = pre::Rect(0, 0, 4, 4);
      box.filled = true;
      box.color = white; // Y=235, U/V=128
      box.alpha = 128;
      Check(drawer.draw_box(f.fb, box) == pre::PreStatus::OK, "J7 alpha=128 返回 OK");
      // (235*128 + 16*127 + 127)/255 = 126
      Check(f.Y(1, 1) == 126, "J7 半透明 Y 为精确混合值 126（不是直接覆盖）");

      TestFrame g(16, 8, PixelFormat::FMT_NV12, 16, 128);
      pre::BoxStyle b2 = box;
      b2.color = blue; // U=90、V=240，底色 U=V=128
      b2.alpha = 128;
      Check(drawer.draw_box(g.fb, b2) == pre::PreStatus::OK, "J7 半透明 U/V 路径返回 OK");
      // (90*128 + 128*127 + 127)/255 = 109
      Check(g.U(1, 1) == 109, "J7 半透明 U 也为混合值 109");
      // (240*128 + 128*127 + 127)/255 = 184
      Check(g.V(1, 1) == 184, "J7 半透明 V 为混合值 184");
      // ★ 关键回归点：4x4 块覆盖 2x2 个色度单元，每个单元只该混合一次。
      //   若按行优先逐像素混 UV，同一单元被复合 4 次 → U 掉到 96 左右（T9 J7 曾抓到）。
      Check(g.U(0, 0) == 109 && g.U(2, 0) == 109 && g.U(0, 2) == 109 && g.U(2, 2) == 109,
            "J7 四个色度单元都只混合一次（U 全部 109，无 alpha 复合）");
      Check(g.V(0, 0) == 184 && g.V(2, 2) == 184, "J7 四个色度单元的 V 同样只混合一次");
    }

    // J7b 半透明空心框：只有四边带覆盖到的单元才混色度，内部单元不动
    {
      TestFrame f(16, 16, PixelFormat::FMT_NV12, 16, 128);
      pre::BoxStyle box;
      box.rect = pre::Rect(2, 2, 8, 8); // 内部像素 x/y ∈ [3,8]
      box.thickness = 1;
      box.filled = false;
      box.color = blue;
      box.alpha = 128;
      Check(drawer.draw_box(f.fb, box) == pre::PreStatus::OK, "J7b 半透明空心框返回 OK");
      // (4,4) 所在的 2x2 单元完全落在内部，不是任何一条边带
      Check(f.Y(4, 4) == 16, "J7b 内部像素未被混合");
      Check(f.U(4, 4) == 128, "J7b 内部色度单元未被混合");
      Check(f.U(2, 2) == 109, "J7b 边框所在色度单元被混合一次（109）");
    }

    // J8 blit（MASK8 最近邻放大 2 倍）：掩码 0..255 决定覆盖度
    {
      TestFrame f(16, 8, PixelFormat::FMT_NV12, 16, 128);
      const uint8_t mask[4] = {0, 255, 255, 0}; // 2x2：右上 + 左下 覆盖
      pre::BlitParam p;
      p.src = mask;
      p.src_width = 2;
      p.src_height = 2;
      p.src_fmt = pre::BlitFormat::MASK8;
      p.dst_rect = pre::Rect(0, 0, 4, 4);
      p.color = white;
      Check(drawer.blit(f.fb, p) == pre::PreStatus::OK, "J8 MASK8 2x 放大返回 OK");
      Check(f.Y(2, 0) == 235, "J8 源 (1,0)=255 → 目标 (2,0) 被画上");
      Check(f.Y(0, 0) == 16, "J8 源 (0,0)=0 → 目标 (0,0) 保持原样");
      Check(f.Y(0, 2) == 235, "J8 源 (0,1)=255 → 目标 (0,2) 被画上");
      Check(f.Y(2, 2) == 16, "J8 源 (1,1)=0 → 目标 (2,2) 保持原样");
    }

    // J9 blit 目标区域越界：裁剪，不越界写
    {
      TestFrame f(16, 8, PixelFormat::FMT_NV12, 16, 128);
      const uint8_t mask[4] = {255, 255, 255, 255};
      pre::BlitParam p;
      p.src = mask;
      p.src_width = 2;
      p.src_height = 2;
      p.dst_rect = pre::Rect(-2, -2, 4, 4);
      p.color = white;
      Check(drawer.blit(f.fb, p) == pre::PreStatus::OK, "J9 负坐标目标区域返回 OK");
      Check(f.Y(0, 0) == 235 && f.Y(1, 1) == 235, "J9 裁剪后可见部分被画上");
      Check(f.Y(2, 0) == 16, "J9 目标区域外的像素不变（裁剪生效）");
    }

    // J10 blit（RGBA 源）：源 alpha=0 跳过，源 alpha=255 走 RGB→YUV
    {
      TestFrame f(16, 8, PixelFormat::FMT_NV12, 16, 128);
      const uint8_t rgba[8] = {255, 255, 255, 0, // (0,0) 全透明
                               255, 0,   0,   255}; // (1,0) 纯红不透明
      pre::BlitParam p;
      p.src = rgba;
      p.src_width = 2;
      p.src_height = 1;
      p.src_fmt = pre::BlitFormat::RGBA8888;
      p.dst_rect = pre::Rect(4, 4, 0, 0); // w/h<=0 → 按源尺寸贴在 (4,4)
      Check(drawer.blit(f.fb, p) == pre::PreStatus::OK, "J10 RGBA 源返回 OK");
      Check(f.Y(4, 4) == 16, "J10 源 alpha=0 → 目标像素保持原样");
      const pre::YuvColor red = pre::FrameDrawer::rgb_to_yuv(255, 0, 0);
      Check(f.Y(5, 4) == red.y && f.U(5, 4) == red.u && f.V(5, 4) == red.v,
            "J10 源 alpha=255 → 目标像素等于 rgb_to_yuv(255,0,0)（RGB→YUV 生效）");
    }

    // J11 BGR888 目标：走 YUV→RGB 反向换算（该分支不经过 locate_pixel）
    {
      TestFrame f(8, 4, PixelFormat::FMT_BGR888, 0, 0);
      pre::BoxStyle box;
      box.rect = pre::Rect(1, 1, 2, 2);
      box.filled = true;
      box.color = blue;
      Check(drawer.draw_box(f.fb, box) == pre::PreStatus::OK, "J11 BGR888 实心框返回 OK");
      // blue=(82,90,240) 反算 ≈ (B,G,R)=(0,1,255)
      Check(Diff(f.Bgr(1, 1, 2), 255) <= 1 && Diff(f.Bgr(1, 1, 0), 0) <= 2 &&
                Diff(f.Bgr(1, 1, 1), 1) <= 3,
            "J11 BGR888 通道顺序正确（B=0 G=1 R=255）");
      Check(f.Bgr(0, 0, 0) == 0 && f.Bgr(0, 0, 2) == 0, "J11 框外像素保持 0");
    }

    // J12 YUV420P 目标：三平面都要写到
    {
      TestFrame f(16, 8, PixelFormat::FMT_YUV420P, 16, 128);
      pre::BoxStyle box;
      box.rect = pre::Rect(4, 2, 4, 4);
      box.filled = true;
      box.color = blue;
      Check(drawer.draw_box(f.fb, box) == pre::PreStatus::OK, "J12 YUV420P 实心框返回 OK");
      Check(f.Y(4, 2) == 82 && f.U(4, 2) == 90 && f.V(4, 2) == 240,
            "J12 YUV420P 的 Y/U/V 三个平面都被写入");
    }

    // J13 非法输入：空指针 / 缺参 → ERR_INVALID_ARG，不崩
    {
      FrameBuffer empty;
      pre::BoxStyle box;
      box.rect = pre::Rect(0, 0, 4, 4);
      Check(drawer.draw_box(empty, box) == pre::PreStatus::ERR_INVALID_ARG,
            "J13 空帧 draw_box → ERR_INVALID_ARG");

      TestFrame f(16, 8, PixelFormat::FMT_NV12, 16, 128);
      pre::BlitParam p; // src 为空
      Check(drawer.blit(f.fb, p) == pre::PreStatus::ERR_INVALID_ARG,
            "J13 blit 缺 src → ERR_INVALID_ARG");
    }

    // J14 性能冒烟：320x180 整帧填充的耗时（只打印数值 + 粗门槛；
    //     量级明显不对（> 20 ms/帧）说明逐像素循环里混进了别的东西）
    {
      TestFrame f(320, 180, PixelFormat::FMT_NV12, 16, 128);
      pre::BoxStyle box;
      box.rect = pre::Rect(0, 0, 320, 180);
      box.filled = true;
      box.color = white;

      const int kRuns = 20;
      const auto t0 = std::chrono::steady_clock::now();
      for (int i = 0; i < kRuns; ++i)
        drawer.draw_box(f.fb, box);
      const auto t1 = std::chrono::steady_clock::now();
      const double ms_per_frame =
          std::chrono::duration<double, std::milli>(t1 - t0).count() / kRuns;
      std::cout << "[INFO] J14 320x180 整帧填充 = " << ms_per_frame << " ms/帧" << std::endl;
      Check(ms_per_frame < 20.0, "J14 整帧填充 < 20 ms/帧（320x180 NV12）");
    }
  }

  // ============================================================
  // K. 节点接线（S4）：draw_once() 真的把元素画到帧上
  //
  // J 段验的是"原语能写对像素"，K 段验的是"节点把配置变成了对原语的调用"：
  // 元素分发、enable 判断、PiP 1:1 搬移、越界跳过。判据同样必须是像素/字节
  // ——S1 阶段（draw_frame 是诚实桩）这些断言全都会失败，正好防回归。
  // 字体一律不加载（配置里不写 font.path），所以文字类元素走"跳过"分支：
  // 那本身也是要断言的行为（缺字体不许崩、不许影响同帧其它元素）。
  // ============================================================
  std::cout << "\n===== K. 节点接线 draw_once（S4） =====" << std::endl;
  {
    const pre::YuvColor red = pre::FrameDrawer::rgb_to_yuv(255, 0, 0);
    const pre::YuvColor green = pre::FrameDrawer::rgb_to_yuv(0, 255, 0);

    // K1 空心红框：返回 true、框角 Y+色度都写、框内不动
    {
      TestFrame f(32, 16, PixelFormat::FMT_NV12, 16, 128);
      OsdNode node;
      node.create(1, "osdk");
      Apply(node, Osd("{\"enable\":true,\"elements\":["
                        "{\"type\":\"box\",\"rect\":[2,2,8,6],\"color\":\"#FF0000\","
                        "\"thickness\":1}]}"));
      Check(node.draw_once(f.fb), "K1 有生效元素时 draw_once 返回 true");
      Check(f.Y(2, 2) == red.y && f.U(2, 2) == red.u && f.V(2, 2) == red.v,
            "K1 框左上角像素 = rgb_to_yuv(255,0,0)");
      Check(f.Y(4, 4) == 16, "K1 空心框内部像素保持原值（没被填充）");
    }

    // K2 enable=false：帧一个字节都不许动（透传语义，零开销的来源）
    {
      TestFrame f(32, 16, PixelFormat::FMT_NV12, 16, 128);
      const std::vector<uint8_t> before = f.buf;
      OsdNode node;
      node.create(1, "osdk");
      Apply(node, Osd("{\"enable\":false,\"elements\":["
                        "{\"type\":\"box\",\"rect\":[0,0,8,8],\"filled\":true}]}"));
      Check(!node.draw_once(f.fb), "K2 enable=false → draw_once 返回 false");
      Check(std::memcmp(before.data(), f.buf.data(), f.buf.size()) == 0,
            "K2 enable=false → 帧一个字节都不变（纯透传）");
    }

    // K3 十字：中心与两条臂的端点都是指定颜色，臂外不动
    {
      TestFrame f(32, 16, PixelFormat::FMT_NV12, 16, 128);
      OsdNode node;
      node.create(1, "osdk");
      Apply(node, Osd("{\"enable\":true,\"elements\":["
                        "{\"type\":\"crosshair\",\"x\":8,\"y\":8,\"size\":3,"
                        "\"color\":\"#00FF00\",\"thickness\":1}]}"));
      Check(node.draw_once(f.fb), "K3 crosshair 元素被画上");
      Check(f.Y(8, 8) == green.y && f.U(8, 8) == green.u,
            "K3 十字中心 = rgb_to_yuv(0,255,0)");
      Check(f.Y(11, 8) == green.y, "K3 右臂端点（x+size）同色");
      Check(f.Y(8, 11) == green.y, "K3 下臂端点（y+size）同色");
      Check(f.Y(4, 4) == 16, "K3 臂外像素保持原值");
    }

    // K4 PiP 1:1：目标区域必须与源区域逐像素相同（不是"画了个框"）
    {
      TestFrame f(32, 16, PixelFormat::FMT_NV12, 16, 128);
      for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x)
          f.fb.data[0][static_cast<size_t>(y) * f.fb.stride[0] + x] =
              static_cast<uint8_t>(40 + y * 8 + x);
      OsdNode node;
      node.create(1, "osdk");
      Apply(node, Osd("{\"enable\":true,\"elements\":["
                        "{\"type\":\"pip\",\"src_rect\":[0,0,8,8],"
                        "\"dst_rect\":[16,8,8,8]}]}"));
      Check(node.draw_once(f.fb), "K4 pip 元素被画上");
      int mismatch = 0;
      for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x)
          if (f.Y(x, y) != f.Y(16 + x, 8 + y))
            ++mismatch;
      Check(mismatch == 0, "K4 pip 1:1 拷贝：目标区域 64 个像素与源区域完全一致");
      Check(f.Y(31, 15) == 16, "K4 目标区域外像素保持原值");
    }

    // K5 PiP 源越界：宁可少画一块，也不许读越界 / 改坏帧
    {
      TestFrame f(32, 16, PixelFormat::FMT_NV12, 16, 128);
      const std::vector<uint8_t> before = f.buf;
      OsdNode node;
      node.create(1, "osdk");
      Apply(node, Osd("{\"enable\":true,\"elements\":["
                        "{\"type\":\"pip\",\"src_rect\":[24,8,16,16],"
                        "\"dst_rect\":[0,0,16,16]}]}"));
      Check(!node.draw_once(f.fb), "K5 pip 源越界 → 本帧没画成（返回 false，不崩）");
      Check(std::memcmp(before.data(), f.buf.data(), f.buf.size()) == 0,
            "K5 pip 源越界 → 帧完全没被改");
    }

    // K6 非 NV12 帧：直接返回 false（不猜格式、不写内存）
    {
      TestFrame f(8, 4, PixelFormat::FMT_BGR888, 0, 0);
      OsdNode node;
      node.create(1, "osdk");
      Apply(node, Osd("{\"enable\":true,\"elements\":["
                        "{\"type\":\"box\",\"rect\":[0,0,4,4],\"filled\":true}]}"));
      Check(!node.draw_once(f.fb), "K6 BGR888 帧 → 返回 false（叠加只支持 NV12）");
      Check(f.Bgr(0, 0, 0) == 0, "K6 BGR888 帧不被改");
    }

    // K7 缺字体：文字跳过，但同帧的其它元素照画
    {
      TestFrame f(64, 16, PixelFormat::FMT_NV12, 16, 128);
      OsdNode node;
      node.create(1, "osdk");
      Apply(node, Osd("{\"enable\":true,\"elements\":["
                        "{\"type\":\"text\",\"text\":\"CAM0\",\"x\":2,\"y\":2,"
                        "\"color\":\"#FFFFFF\"},"
                        "{\"type\":\"box\",\"rect\":[40,2,8,8],\"color\":\"#FF0000\","
                        "\"thickness\":1}]}"));
      Check(node.draw_once(f.fb), "K7 缺字体 → 文字跳过、同帧 box 照画（返回 true）");
      Check(f.Y(40, 2) == red.y, "K7 文字跳过不影响后面的 box");
    }

    // K8 track 无字体：边框照画、label 跳过
    {
      TestFrame f(64, 16, PixelFormat::FMT_NV12, 16, 128);
      OsdNode node;
      node.create(1, "osdk");
      Apply(node, Osd("{\"enable\":true,\"elements\":["
                        "{\"type\":\"track\",\"rect\":[4,4,16,8],\"label\":\"car 0.9\","
                        "\"color\":\"#FF0000\",\"thickness\":1}]}"));
      Check(node.draw_once(f.fb), "K8 track 无字体 → 框照画（label 跳过）");
      Check(f.Y(4, 4) == red.y && f.U(4, 4) == red.u, "K8 track 边框 = 指定颜色");
    }
  }

  // ============================================================
  // L. PiP 后端（S5）：RGA 两段式 vs CPU 兜底
  //
  // 为什么单列一段：K4 只能证明"画出来是对的"，CPU 与 RGA 都能让它 PASS ——
  // 分不清到底是谁画的（B24 假绿灯的同一个坑）。所以这里既查 pip_stats()
  // 的分后端计数，也查"两条后端在同样输入下逐字节等价"。
  // 真 RGA 断言需要 dma-buf：本机（rk3588）由 FrameBuffer::Allocate 拿到 MPP DRM；
  // 拿不到时打 SKIP —— 不假装通过，也不把平台差异算成失败。
  // ============================================================
  std::cout << "\n===== L. PiP 后端 RGA 两段式（S5） =====" << std::endl;
  {
    // L1 后端自报：只能是这三种之一（"rga" 或两种明确的不能用原因）
    {
      OsdNode node;
      node.create(1, "osdl");
      const std::string be = node.pip_backend();
      Check(be == "rga" || be == "cpu(no-rga)" || be == "cpu(version-mismatch)",
            "L1 pip_backend() 取值合法（当前 = " + be + "）");
    }

    // L2 无 dma-buf 的帧（BindMemory 视图）→ 必须走 CPU，且不许冒充 rga
    {
      TestFrame f(64, 32, PixelFormat::FMT_NV12, 16, 128);
      for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 16; ++x)
          f.fb.data[0][static_cast<size_t>(y) * f.fb.stride[0] + x] =
              static_cast<uint8_t>(30 + y * 16 + x);
      OsdNode node;
      node.create(1, "osdl");
      Apply(node, Osd("{\"enable\":true,\"elements\":["
                      "{\"type\":\"pip\",\"src_rect\":[0,0,16,16],"
                      "\"dst_rect\":[32,16,16,16]}]}"));
      Check(node.draw_once(f.fb), "L2 fd<0 的帧：pip 仍被画上（走 CPU）");
      const OsdNode::PipStats s = node.pip_stats();
      Check(s.cpu == 1 && s.rga == 0 && s.fallback == 0,
            "L2 fd<0 → 计入 cpu=1、rga=0、fallback=0（没冒充硬件）");
      int mismatch = 0;
      for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 16; ++x)
          if (f.Y(x, y) != f.Y(32 + x, 16 + y))
            ++mismatch;
      Check(mismatch == 0, "L2 CPU 兜底：目标区 256 个像素与源区一致");
    }

    // L3 有 dma-buf 但配置 engine.rga_pip=false → 强制 CPU
    //   帧用 640x360：RGA 在这块板上跑得动的尺寸（S5 探针：rect 宽 ≥ 68 且 stride 16 对齐）
    {
      FrameBuffer drm;
      if (!AllocDrmFrame(drm, 640, 360))
      {
        std::cout << "[SKIP] L3~L6 拿不到 dma-buf 帧（非 rk3588 或 MPP 不可用）" << std::endl;
      }
      else
      {
        FillPattern(drm);
        OsdNode node;
        node.create(1, "osdl");
        Apply(node, Osd("{\"enable\":true,\"engine\":{\"rga_pip\":false},"
                        "\"elements\":[{\"type\":\"pip\",\"src_rect\":[0,0,160,90],"
                        "\"dst_rect\":[320,180,160,90]}]}"));
        Check(node.draw_once(drm), "L3 rga_pip=false + dma-buf 帧：pip 被画上");
        const OsdNode::PipStats s = node.pip_stats();
        Check(s.cpu == 1 && s.rga == 0,
              "L3 rga_pip=false → 即使有 fd 也走 CPU（cpu=1、rga=0）");
      }
    }

    // L3b 窄框（宽 < 68）→ 直接 CPU：驱动在这条路径上对窄框一律 EIO，
    //     与其每帧塞一个必失败的 job，不如在节点里就挡掉（stats 里 rga=0、fallback=0）
    {
      FrameBuffer drm;
      if (AllocDrmFrame(drm, 640, 360))
      {
        FillPattern(drm);
        OsdNode node;
        node.create(1, "osdl");
        Apply(node, Osd("{\"enable\":true,\"elements\":["
                        "{\"type\":\"pip\",\"src_rect\":[0,0,64,32],"
                        "\"dst_rect\":[200,100,64,32]}]}"));
        Check(node.draw_once(drm), "L3b 64 宽 PiP + dma-buf 帧：仍被画上");
        const OsdNode::PipStats s = node.pip_stats();
        Check(s.cpu == 1 && s.rga == 0 && s.fallback == 0,
              "L3b 框宽 64 < 68 → 直接走 CPU（没往驱动里塞必失败的 job）");
      }
    }

    // L4 目标框越界（只有一部分在帧内）→ RGA 不做裁剪，必须回退 CPU：
    //   硬件路径若硬写会把 dst 尾部写到缓冲之外（比画错更严重），所以这里
    //   断言"回退 + 可见区仍然逐像素正确"。
    {
      FrameBuffer drm;
      if (AllocDrmFrame(drm, 640, 360))
      {
        FillPattern(drm);
        std::vector<uint8_t> src_block(static_cast<size_t>(160) * 90);
        for (int y = 0; y < 90; ++y)
          for (int x = 0; x < 160; ++x)
            src_block[static_cast<size_t>(y) * 160 + x] =
                drm.data[0][static_cast<size_t>(y) * drm.stride[0] + x];

        OsdNode node;
        node.create(1, "osdl");
        Apply(node, Osd("{\"enable\":true,\"elements\":["
                        "{\"type\":\"pip\",\"src_rect\":[0,0,160,90],"
                        "\"dst_rect\":[560,270,160,90]}]}"));
        Check(node.draw_once(drm), "L4 dst 越界：pip 仍被画上（回退 CPU）");
        const OsdNode::PipStats s = node.pip_stats();
        Check(s.cpu == 1 && s.rga == 0 && s.fallback == 0,
              "L4 dst 越界 → 直接走 CPU（rga=0；没尝试硬件，故 fallback=0）");
        int mismatch = 0;
        for (int y = 0; y < 90; ++y)
          for (int x = 0; x < 80; ++x) // 可见区只有 560..639 这 80 列（行 270..359 全可见）
            if (drm.data[0][static_cast<size_t>(270 + y) * drm.stride[0] + 560 + x] !=
                src_block[static_cast<size_t>(y) * 160 + x])
              ++mismatch;
        Check(mismatch == 0, "L4 裁剪后可见区 7200 个像素仍与源区一致");
        Check(drm.data[0][static_cast<size_t>(270) * drm.stride[0] + 559] ==
                  static_cast<uint8_t>((559 * 3 + 270 * 5) & 0xFF),
              "L4 目标区左侧一列（x=559）没被写");
      }
    }

    // L5 RGA 与 CPU 逐字节等价：同一份图案、同一份配置、两个后端各画一次。
    //   源与目标故意**相交**（src(0,0) → dst(160,90)），一次验到两件事：
    //     ① RGA 两段式经 pip_buf 中转，不会在帧内自我覆盖
    //     ② 硬件的 1:1 搬移与 CPU 那份字节级相同（stride / 偏移都没算错）
    //   中转缓冲是 160 宽（stride 恰好 16 对齐），第二段 drect 偏移 160/90 都是偶数。
    {
      FrameBuffer a;
      FrameBuffer b;
      if (!AllocDrmFrame(a, 640, 360) || !AllocDrmFrame(b, 640, 360))
      {
        std::cout << "[SKIP] L5 需要两块 dma-buf 帧，未拿到" << std::endl;
      }
      else
      {
        FillPattern(a);
        FillPattern(b);

        const std::string cfg = Osd("{\"enable\":true,\"elements\":["
                                    "{\"type\":\"pip\",\"src_rect\":[0,0,160,90],"
                                    "\"dst_rect\":[160,90,160,90]}]}");

        OsdNode hw;
        hw.create(1, "osdl");
        Apply(hw, cfg);
        const bool hw_ok = hw.draw_once(a);

        // CPU 参照：另一块 DRM 内存的 BindMemory 视图（fd=-1 → 必走 CPU）
        FrameBuffer view;
        view.BindMemory(b.data[0], 640, 360, PixelFormat::FMT_NV12, 1);
        OsdNode sw;
        sw.create(1, "osdl");
        Apply(sw, cfg);
        const bool sw_ok = sw.draw_once(view);

        Check(hw_ok && sw_ok, "L5 两条后端都画成功");
        const OsdNode::PipStats hs = hw.pip_stats();
        const OsdNode::PipStats ss = sw.pip_stats();
        Check(ss.cpu == 1 && ss.rga == 0, "L5 CPU 参照确实是 CPU 画的");

        const std::string be = hw.pip_backend();
        if (be == "rga")
          Check(hs.rga == 1 && hs.cpu == 0 && hs.fallback == 0,
                "L5 后端=rga：这一帧逐帧走硬件（rga=1、cpu=0、fallback=0）");
        else
          Check(hs.cpu == 1 && hs.rga == 0, "L5 后端=" + be + " 时如实走 CPU（rga=0）");

        // 只比较 Y+UV 的连续区（stride == width，正好 1.5*w*h 字节）
        const size_t cmp_bytes = static_cast<size_t>(640) * 360 * 3 / 2;
        Check(std::memcmp(a.data[0], b.data[0], cmp_bytes) == 0,
              "L5 RGA 与 CPU 结果逐字节一致（含源/目标相交的场景）");
      }
    }

    // L6 逻辑宽 68（stride 必须 padding 到 80）→ 仍然走硬件且像素正确。
    //   这条专门盯 ensure_pip_buf 的 align=16：中转缓冲按 stride=68 分配时驱动
    //   直接 EIO（S5 探针 ①）；节点若把 align 参数改回 1，本用例会立刻变红。
    {
      FrameBuffer drm;
      if (AllocDrmFrame(drm, 640, 360))
      {
        FillPattern(drm);
        std::vector<uint8_t> src_block(static_cast<size_t>(68) * 48);
        for (int y = 0; y < 48; ++y)
          for (int x = 0; x < 68; ++x)
            src_block[static_cast<size_t>(y) * 68 + x] =
                drm.data[0][static_cast<size_t>(y) * drm.stride[0] + x];

        OsdNode node;
        node.create(1, "osdl");
        Apply(node, Osd("{\"enable\":true,\"elements\":["
                        "{\"type\":\"pip\",\"src_rect\":[0,0,68,48],"
                        "\"dst_rect\":[200,100,68,48]}]}"));
        Check(node.draw_once(drm), "L6 68 宽 PiP（stride 需 padding）被画上");

        const OsdNode::PipStats s = node.pip_stats();
        const std::string be = node.pip_backend();
        if (be == "rga")
          Check(s.rga == 1 && s.fallback == 0,
                "L6 后端=rga：68 宽也走硬件（中转缓冲 stride 已按 16 对齐）");
        else
          Check(s.cpu == 1 && s.rga == 0, "L6 后端=" + be + " 时如实走 CPU");

        int mismatch = 0;
        for (int y = 0; y < 48; ++y)
          for (int x = 0; x < 68; ++x)
            if (drm.data[0][static_cast<size_t>(100 + y) * drm.stride[0] + 200 + x] !=
                src_block[static_cast<size_t>(y) * 68 + x])
              ++mismatch;
        Check(mismatch == 0, "L6 目标区 3264 个像素与源区一致（stride 没串行）");
      }
    }
  }

  // ============================================================
  // M 段：参数对象（热更 / 回执 / 关机回写）
  //
  // 这一段盯的是"配置能不能在运行期改，改完能不能留下"：
  //   M1 装载后 hot_dump 不带元信息、dirty=false
  //   M2 整节点开关：关掉后整帧 memcmp 无差异（一个字节都不写）
  //   M3 单元素开关：按类型名 / 显式 id / 自动 id 三种寻址；元素仍在数组里
  //   M4 改颜色：像素真的变色（Y/U/V 与 rgb_to_yuv 完全一致）
  //   M5 非法 patch：整体拒绝且参数一字未改（含"第 2 条失败 → 第 1 条也不生效"）
  //   M6 追加 / 删除元素
  //   M7 回写文件：段内新值生效、_comment 保留、其它段不动、无 .tmp、往返一致
  //   M8 内联配置明确拒绝回写（不猜文件）
  //   M9 绘制线程与热更线程并发：300 次全部成功，参数不撕裂
  // 不碰硬件、不起节点线程（M9 的绘制循环是测试自己起的线程）。
  // ============================================================
  std::cout << "\n===== M. 参数对象：热更 / 回执 / 关机回写 =====" << std::endl;

  {
    OsdNode node;
    node.create(0, "osdm");
    Apply(node, Osd(R"json({"enable":true,
        "_include_file":"/tmp/evs_t9_osd.json","_include_key":"channels/0",
        "elements":[{"id":"title","type":"text","text":"A","x":4,"y":4},
                    {"type":"crosshair","x":40,"y":40,"size":4,"color":"#00FF00"}]})json"));

    Check(node.is_enabled() && node.element_count() == 2,
          "M1 参数对象装载成功（2 个生效元素）");
    const std::string dump = node.hot_dump();
    Check(dump.find("_include_file") == std::string::npos &&
              dump.find("_include_key") == std::string::npos,
          "M1 hot_dump() 不带 _include_* 元信息（回执只给用户配置）");
    Check(node.hot_include_file() == "/tmp/evs_t9_osd.json" &&
              node.hot_include_key() == "channels/0",
          "M1 回写目标（文件 + 段）被参数对象记住");
    Check(!node.hot_dirty(), "M1 刚装载 dirty=false（不会凭空回写文件）");
    Check(node.config().elements.size() == 2 &&
              node.config().elements[0].id == "title" &&
              node.config().elements[0].id_explicit,
          "M1 显式 id 进入快照");
    Check(node.config().elements[1].id == "crosshair#1" &&
              !node.config().elements[1].id_explicit,
          "M1 未配 id 的元素自动生成 \"type#下标\"（热更可作为寻址口径）");
  }

  {
    OsdNode node;
    node.create(0, "osdm");
    Apply(node, Osd(R"json({"enable":true,
        "elements":[{"type":"box","rect":[8,8,40,24],"color":"#FF0000","thickness":2}]})json"));

    TestFrame tf(160, 96, PixelFormat::FMT_NV12, 40, 128);
    Check(node.draw_once(tf.fb), "M2 热更前：框被画上");
    Check(tf.Y(8, 8) != 40, "M2 框确实改了像素");

    std::string err;
    Check(node.hot_set_enabled(false, &err) && !node.is_enabled(),
          "M2 hot_set_enabled(false) 成功（不重建节点）");
    Check(node.hot_dirty(), "M2 热更后 dirty=true（等退出时回写）");

    TestFrame a(160, 96, PixelFormat::FMT_NV12, 40, 128);
    TestFrame b(160, 96, PixelFormat::FMT_NV12, 40, 128);
    Check(!node.draw_once(a.fb), "M2 关掉后 draw_once 返回 false");
    Check(std::memcmp(a.buf.data(), b.buf.data(), a.buf.size()) == 0,
          "M2 关掉后整帧 memcmp 全 0 差异（一个字节都不写）");

    Check(node.hot_set_enabled(true, &err) && node.is_enabled(), "M2 再打开成功");
    TestFrame c(160, 96, PixelFormat::FMT_NV12, 40, 128);
    Check(node.draw_once(c.fb) && c.Y(8, 8) == tf.Y(8, 8),
          "M2 重开后画出的像素与关闭前一致");
  }

  {
    OsdNode node;
    node.create(0, "osdm");
    Apply(node, Osd(R"json({"enable":true,"elements":[
        {"id":"title","type":"text","text":"X","x":4,"y":4},
        {"type":"crosshair","x":80,"y":48,"size":6,"color":"#00FF00","thickness":2}]})json"));

    TestFrame before(160, 96, PixelFormat::FMT_NV12, 40, 128);
    Check(node.draw_once(before.fb), "M3 热更前：十字画上");
    const uint8_t cross_y = before.Y(80, 48);
    Check(cross_y != 40, "M3 十字确实改了像素");

    std::string err;
    Check(node.hot_set_element_enabled("crosshair", false, &err),
          "M3 按类型名关掉十字");
    Check(node.config().elements.size() == 2 && node.config().active_count() == 1 &&
              node.element_count() == 1,
          "M3 元素仍在数组里但 enable=false（可以再打开，不是删掉）");

    TestFrame off(160, 96, PixelFormat::FMT_NV12, 40, 128);
    node.draw_once(off.fb);
    Check(off.Y(80, 48) == 40, "M3 关掉后十字位置恢复底色");

    Check(node.hot_set_element_enabled("crosshair", true, &err), "M3 再打开十字");
    TestFrame on(160, 96, PixelFormat::FMT_NV12, 40, 128);
    node.draw_once(on.fb);
    Check(on.Y(80, 48) == cross_y, "M3 重开后的像素与原来完全一致");

    Check(node.hot_set_element_enabled("title", false, &err),
          "M3 按显式 id 关掉元素成功");
    Check(node.hot_set_element_enabled("crosshair#1", true, &err),
          "M3 按自动 id（crosshair#1）寻址成功");
    Check(!node.hot_set_element_enabled("nope", false, &err) &&
              err.find("selector") != std::string::npos,
          "M3 不存在的 selector 被拒（err 带可用写法）");
  }

  {
    OsdNode node;
    node.create(0, "osdm");
    Apply(node, Osd(R"json({"enable":true,"elements":[
        {"type":"box","rect":[8,8,40,24],"color":"#FFFFFF","filled":true}]})json"));

    TestFrame before(160, 96, PixelFormat::FMT_NV12, 40, 128);
    node.draw_once(before.fb);
    const pre::YuvColor white = pre::FrameDrawer::rgb_to_yuv(255, 255, 255);
    Check(before.Y(20, 20) == white.y && before.U(20, 20) == white.u &&
              before.V(20, 20) == white.v,
          "M4 热更前像素是白色（rgb_to_yuv 口径）");

    std::string err;
    Check(node.hot_set_element_color("box", "#FF0000", &err),
          "M4 hot_set_element_color(\"box\", \"#FF0000\") 成功");
    const pre::YuvColor red = pre::FrameDrawer::rgb_to_yuv(255, 0, 0);
    TestFrame after(160, 96, PixelFormat::FMT_NV12, 40, 128);
    node.draw_once(after.fb);
    Check(after.Y(20, 20) == red.y && after.U(20, 20) == red.u &&
              after.V(20, 20) == red.v,
          "M4 热更后同一位置变成红色（Y/U/V 逐分量一致）");
    Check(node.hot_dump().find("#FF0000") != std::string::npos,
          "M4 回执里的颜色已是用户写法 \"#FF0000\"（不是换算后的 YUV）");
    Check(!node.hot_set_element_color("box", "#00FF00", &err, "nope") &&
              err.find("field") != std::string::npos,
          "M4 不支持的颜色字段被拒（只认 color / bg_color / border_color）");
  }

  // M5：非法 patch 必须整体回滚（"第 2 条失败 → 第 1 条也不能生效"）
  {
    OsdNode node;
    node.create(0, "osdm");
    Apply(node, Osd(R"json({"enable":true,"elements":[
        {"type":"box","rect":[8,8,40,24],"color":"#FFFFFF","filled":true}]})json"));

    const std::string before = node.hot_dump();
    std::string err;

    Check(!node.hot_apply_patch(
              R"json({"elements":[{"select":{"type":"box"},"color":"zzz"}]})json", &err) &&
              err.find("color") != std::string::npos,
          "M5 非法颜色被拒（err=\"" + err + "\"）");
    Check(node.hot_dump() == before, "M5 被拒后参数对象一字未改");

    Check(!node.hot_apply_patch(R"json({"bogus":1})json", &err) &&
              err.find("未知字段") != std::string::npos,
          "M5 未知 patch 字段被拒（控制面拒绝拼写错误，不是静默忽略）");

    Check(!node.hot_apply_patch(
              R"json({"elements":[{"select":{"type":"box"},"enable":false},
                                  {"select":{"index":9},"enable":true}]})json",
              &err) &&
              err.find("越界") != std::string::npos,
          "M5 第二条 select 越界 → 整条 patch 失败");
    Check(node.hot_dump() == before && node.config().active_count() == 1,
          "M5 第 1 条的 enable=false 没有半途生效（原子性）");

    Check(node.hot_apply_patch(
              R"json({"enable":true,"engine":{"rga_pip":false},
                      "elements":[{"select":{"type":"box"},"color":"#00FF00"}]})json",
              &err),
          "M5 合法 patch（段级 + 元素级混合）成功");
    Check(!node.config().engine.rga_pip, "M5 patch 同时改了 engine.rga_pip");
  }

  // M6：追加 / 删除元素
  {
    OsdNode node;
    node.create(0, "osdm");
    Apply(node, Osd(R"json({"enable":true,"elements":[
        {"type":"box","rect":[8,8,40,24],"thickness":2}]})json"));
    std::string err;

    Check(node.hot_apply_patch(
              R"json({"elements":[{"id":"x2","type":"crosshair","x":60,"y":30,"size":4}]})json",
              &err),
          "M6 不带 select 的条目 = 追加新元素");
    Check(node.config().elements.size() == 2 && node.element_count() == 2,
          "M6 追加后两个生效元素");

    Check(node.hot_apply_patch(
              R"json({"elements":[{"select":{"id":"x2"},"remove":true}]})json", &err),
          "M6 按 id 删除元素成功");
    Check(node.config().elements.size() == 1, "M6 删除后只剩 1 个元素");

    Check(!node.hot_apply_patch(
              R"json({"elements":[{"select":{"id":"x2"},"enable":false}]})json", &err) &&
              err.find("没有匹配") != std::string::npos,
          "M6 删掉的 id 再寻址被拒（不静默成功）");
  }

  // M7：回写文件（段内新值 / _comment 保留 / 其它段不动 / 无 .tmp / 往返一致）
  {
    const std::string path = "/tmp/evs_t9_osd_writeback.json";
    {
      std::ofstream ofs(path.c_str());
      ofs << R"json({
  "_comment": "整份文件的说明（回写不能动它）",
  "general": {
    "_comment": "通用段不动",
    "enable": false,
    "elements": [{"type": "text", "text": "GEN", "x": 8, "y": 8}]
  },
  "channels": {
    "0": {
      "_comment": "ch-0 段的说明",
      "enable": true,
      "src_slot": "nv12",
      "elements": [{"type": "box", "rect": [0, 0, 10, 10], "thickness": 1,
                    "color": "#FFFFFF"}]
    }
  }
})json";
    }

    OsdNode node;
    node.create(0, "osdm");
    Apply(node, Osd(R"json({"enable":true,"_include_file":")json" + path +
                            R"json(","_include_key":"channels/0","elements":[
        {"type":"box","rect":[0,0,10,10],"thickness":1,"color":"#FFFFFF"}]})json"));
    std::string err;

    Check(node.hot_include_file() == path && node.hot_include_key() == "channels/0",
          "M7 回写目标来自 _include_file / _include_key");
    Check(node.hot_set_element_enabled("box", false, &err), "M7 热更（关掉 box）");
    Check(node.hot_dirty(), "M7 dirty=true");
    Check(node.hot_save_now(&err), "M7 hot_save_now() 回写成功（err=\"" + err + "\"）");
    Check(!node.hot_dirty(), "M7 回写后 dirty 清零（不会重复写）");

    std::string after;
    Check(ReadWholeFile(path, after), "M7 回写后文件可读");
    json doc;
    bool parsed = true;
    try
    {
      doc = json::parse(after);
    }
    catch (const std::exception &)
    {
      parsed = false;
    }
    Check(parsed, "M7 回写后的文件仍是合法 JSON");
    Check(doc["channels"]["0"]["elements"][0]["enable"] == false,
          "M7 段内已经是新值（box 的 enable=false）");
    Check(after.find("ch-0 段的说明") != std::string::npos,
          "M7 段内 _comment 被保留（热更不会丢注释）");
    Check(after.find("通用段不动") != std::string::npos &&
              after.find("GEN") != std::string::npos,
          "M7 general 段一个字都没动");
    Check(after.find("整份文件的说明") != std::string::npos,
          "M7 顶层 _comment 保留");
    Check(after.find("_include_file") == std::string::npos &&
              after.find("_include_key") == std::string::npos,
          "M7 元信息没有写进配置文件");

    std::string tmp_text;
    Check(!ReadWholeFile(path + ".tmp", tmp_text), "M7 没有 .tmp 残留");

    // M7b：关机路径 —— stop() 自己回写（真实进程退出时走的就是这条，不需要谁显式调）
    Check(node.hot_set_enabled(false, &err), "M7b 再热更一次（整节点关闭）");
    Check(node.hot_dirty(), "M7b dirty=true");
    node.stop(); // 没起过线程也安全（幂等）；只走"退出时回写"分支
    std::string after_stop;
    json doc2;
    bool ok2 = ReadWholeFile(path, after_stop);
    if (ok2)
    {
      try
      {
        doc2 = json::parse(after_stop);
      }
      catch (const std::exception &)
      {
        ok2 = false;
      }
    }
    Check(ok2 && doc2["channels"]["0"]["enable"] == false,
          "M7b stop() 自动回写（关机落盘不需要显式调用）");
    Check(!node.hot_dirty(), "M7b 回写后 dirty 清零（析构里再调 stop() 不会重复写）");

    // 往返：把回写后的段重新装载一次，参数对象应与内存里的一致（模拟重启）
    //   注意 `_comment`：内存里的 raw 本来没有注释，回写时把原文件的 `_comment`
    //   带了回去（"热更不能丢注释"），所以比较前把注释字段剔掉。
    OsdNode reboot;
    reboot.create(0, "osdm2");
    json wrap;
    // 用"文件现在的样子"装载（M7b 之后文件又被写过一次）
    json final_doc = json::parse(after_stop);
    wrap["osd"] = final_doc["channels"]["0"];
    Apply(reboot, wrap.dump());

    json mine = json::parse(node.hot_dump());
    json reread = json::parse(reboot.hot_dump());
    mine.erase("_comment");
    reread.erase("_comment");
    Check(mine == reread, "M7 往返一致：重启后装载出的参数 == 关机前内存里的参数");
    Check(reboot.config().active_count() == 0, "M7 重启后 box 仍然是关的（真的落盘了）");
  }

  // M8：内联配置明确拒绝回写（不猜 node.json 的哪一段）
  {
    OsdNode node;
    node.create(0, "osdm");
    Apply(node, Osd(R"json({"enable":true,
        "elements":[{"type":"crosshair","x":10,"y":10,"size":2}]})json"));
    std::string err;
    Check(node.hot_set_enabled(false, &err), "M8 内联配置也能热更（本进程内生效）");
    Check(node.hot_include_file().empty(), "M8 内联配置没有回写目标");
    Check(!node.hot_save_now(&err) && err.find("无法回写") != std::string::npos,
          "M8 内联配置明确拒绝回写（err=\"" + err + "\"）");
  }

  // M9：绘制线程与热更线程并发（COW 快照不撕裂）
  {
    OsdNode node;
    node.create(0, "osdm");
    Apply(node, Osd(R"json({"enable":true,"elements":[
        {"type":"box","rect":[4,4,32,16],"thickness":1}]})json"));

    std::atomic<bool> stop(false);
    std::thread drawer([&node, &stop]() {
      TestFrame f(160, 96, PixelFormat::FMT_NV12, 40, 128);
      while (!stop.load())
        node.draw_once(f.fb);
    });

    int ok = 0;
    for (int i = 0; i < 300; ++i)
    {
      std::string err;
      const char *patch = (i % 2) ? R"json({"enable":true})json"
                                  : R"json({"engine":{"rga_pip":true}})json";
      if (node.hot_apply_patch(patch, &err))
        ++ok;
    }
    stop = true;
    drawer.join();

    Check(ok == 300, "M9 绘制线程并行时 300 次热更全部成功");
    Check(node.config().elements.size() == 1 && node.element_count() == 1,
          "M9 并发后参数仍然完整（元素数没被撕裂）");
  }

  // ============================================================
  // O. AI 元素（M2-2）：OSD 从块上 "ai" 槽位读检测结果画框 + 标签
  //
  // 为什么单列一段：K 段证明"配置 → 像素"这条链对静态元素成立；AI 元素的
  // 输入多了一个维度 —— 检测结果是**运行期才知道的数据**，于是多了三条
  // 必须钉住的行为：
  //   · 没有结果时零像素改动（否则没接 AiNode 的链路会被画糊 / 崩）；
  //   · 有结果时框的几何与 DetBox 逐像素一致（差 1 px 就是框偏）；
  //   · 标签内容可断言语义（无字体环境靠 OsdAiLabelText 纯函数兜住）。
  // 本轮不测"高帧率下 20 个框的开销"（属于实跑范畴，证据见 TESTLOG §5.73）。
  // ============================================================
  std::cout << "\n===== O. AI 元素（M2-2） =====" << std::endl;
  {
    // O1 只写 type 就合法，默认值逐条钉住（默认值就是文档里的默认值）
    {
      OsdConfig cfg;
      std::string err;
      Check(OsdNode::ParseConfig(
                Osd(R"json({"enable":true,"elements":[{"type":"ai"}]})json"), cfg, err),
            "O1 只有 type=ai 的段合法");
      Check(cfg.elements.size() == 1 && cfg.elements[0].type == OsdElementType::AI,
            "O1 元素类型解析为 AI");
      Check(cfg.elements[0].id == "ai#0", "O1 自动 id = ai#0");
      Check(cfg.elements[0].label_mode == 2, "O1 默认 label_mode=2（类名 + 置信度）");
      Check(cfg.elements[0].max_labels == 10, "O1 默认 max_labels=10");
      Check(cfg.elements[0].thickness == 2, "O1 默认 thickness=2");
      Check(!cfg.elements[0].draw_bg, "O1 默认不铺文字底块（与 track 一致）");
      Check(cfg.needs_ai(), "O1 needs_ai()=true（run() 据此去读 \"ai\" 槽位）");
    }

    // O2 label 的四个合法取值 → label_mode 0/1/2/3
    {
      const char *names[4] = {"none", "cls", "cls_score", "score"};
      bool ok = true;
      for (int i = 0; i < 4; ++i)
      {
        OsdConfig cfg;
        std::string err;
        const std::string seg =
            Osd(std::string("{\"enable\":true,\"elements\":[{\"type\":\"ai\","
                            "\"label\":\"") + names[i] + "\"}]}");
        if (!OsdNode::ParseConfig(seg, cfg, err))
          ok = false;
        else if (cfg.elements.empty() || cfg.elements[0].label_mode != i)
          ok = false;
      }
      Check(ok, "O2 label=none/cls/cls_score/score → label_mode=0/1/2/3");
    }

    // O3 非法 label 被拒，且错误串里带可用取值（否则用户不知道该写什么）
    CheckReject(
        Osd(R"json({"enable":true,"elements":[{"type":"ai","label":"person"}]})json"),
        "可用：none / cls / cls_score / score",
        "O3 label 写成静态文本（person）被拒，并提示可用取值");

    // O4 max_labels 边界：0 与 101 都拒（1~100）
    CheckReject(
        Osd(R"json({"enable":true,"elements":[{"type":"ai","max_labels":0}]})json"),
        "max_labels", "O4 max_labels=0 被拒");
    CheckReject(
        Osd(R"json({"enable":true,"elements":[{"type":"ai","max_labels":101}]})json"),
        "max_labels", "O4 max_labels=101 被拒");
    CheckAccept(
        Osd(R"json({"enable":true,"elements":[{"type":"ai","max_labels":1}]})json"),
        "O4 max_labels=1 合法");

    // O5 空心框线宽必须 >= 1（filled=true 才允许 0）
    CheckReject(
        Osd(R"json({"enable":true,"elements":[{"type":"ai","thickness":0}]})json"),
        "thickness", "O5 ai 空心框 thickness=0 被拒");
    CheckAccept(Osd(R"json({"enable":true,"elements":[{"type":"ai","thickness":0,
        "filled":true}]})json"), "O5 filled=true + thickness=0 合法（实心框）");

    // O6 热更按类型名命中 "ai"（SelectorToJson 的类型表从 5 项扩到 6 项，
    //    这里就是防止"加了类型但选择器表忘了加"）
    {
      OsdNode node;
      node.create(0, "osdo");
      Apply(node, Osd(R"json({"enable":true,"elements":[{"type":"ai"}]})json"));
      std::string err;
      Check(node.hot_set_element_enabled("ai", false, &err),
            "O6 热更 selector=\"ai\" 命中（err=\"" + err + "\"）");
      Check(node.element_count() == 0, "O6 关掉后生效元素数 = 0");
      Check(!node.config().needs_ai(), "O6 关掉后 needs_ai()=false（不再读槽位）");

      // 再打开：ai 元素回到生效集合（热更不该把它从数组里删掉）
      Check(node.hot_set_element_enabled("ai", true, &err), "O6 再打开成功");
      Check(node.config().needs_ai(), "O6 再打开后 needs_ai()=true");
    }

    // O7 needs_ai() 只看"生效的" AI 元素：enable=false 的元素不该让节点去查槽位
    {
      OsdConfig cfg;
      std::string err;
      Check(OsdNode::ParseConfig(Osd(R"json({"enable":true,"elements":[
                {"type":"text","text":"X","x":0,"y":0}]})json"), cfg, err) &&
                !cfg.needs_ai(),
            "O7 只有 text 元素 → needs_ai()=false");
      Check(OsdNode::ParseConfig(Osd(R"json({"enable":true,"elements":[
                {"type":"ai","enable":false}]})json"), cfg, err) &&
                !cfg.needs_ai(),
            "O7 只有 enable=false 的 ai 元素 → needs_ai()=false");
    }

    // O8 COCO 类名表（yolov8n 的输出顺序）+ 越界兜底
    Check(std::string(OsdAiClassName(0)) == "person", "O8 cls=0 → person");
    Check(std::string(OsdAiClassName(2)) == "car", "O8 cls=2 → car");
    Check(std::string(OsdAiClassName(79)) == "toothbrush",
          "O8 cls=79 → toothbrush（表尾）");
    Check(std::string(OsdAiClassName(80)) == "cls80",
          "O8 cls=80 越界 → cls80（不返回 NULL）");
    Check(std::string(OsdAiClassName(-1)) == "cls-1", "O8 cls=-1 越界 → cls-1");

    // O9 标签文本：四种模式的**字符串**（无字体环境唯一能断言的形态）
    {
      DetBox b;
      b.cls = 0;
      b.score = 0.87f;
      b.x = 10;
      b.y = 20;
      b.w = 30;
      b.h = 40;
      Check(OsdAiLabelText(b, 0).empty(), "O9 mode=0 → 空串（不画标签）");
      Check(OsdAiLabelText(b, 1) == "person", "O9 mode=1 → 类名");
      Check(OsdAiLabelText(b, 2) == "person 0.87",
            "O9 mode=2 → 类名 + 两位小数置信度");
      Check(OsdAiLabelText(b, 3) == "0.87", "O9 mode=3 → 只有置信度");
      Check(OsdAiLabelText(b, 9).empty(), "O9 未知 mode → 空串（防御性兜底）");
    }

    const pre::YuvColor green = pre::FrameDrawer::rgb_to_yuv(0, 255, 0);

    // O10 没有检测结果（ai=NULL）：帧一个字节都不许动、返回 false
    {
      TestFrame f(32, 16, PixelFormat::FMT_NV12, 16, 128);
      const std::vector<uint8_t> before = f.buf;
      OsdNode node;
      node.create(1, "osdo");
      Apply(node, Osd(R"json({"enable":true,"elements":[{"type":"ai"}]})json"));
      Check(!node.draw_once(f.fb, NULL), "O10 ai=NULL → draw_once 返回 false");
      Check(std::memcmp(before.data(), f.buf.data(), f.buf.size()) == 0,
            "O10 ai=NULL → 帧一个字节都不变");
      Check(node.ai_box_total() == 0, "O10 ai=NULL → 累计画框数仍为 0");
    }

    // O11 boxes 为空（有结果但画面里没目标）：同上；"没目标"不是画错
    {
      TestFrame f(32, 16, PixelFormat::FMT_NV12, 16, 128);
      const std::vector<uint8_t> before = f.buf;
      OsdNode node;
      node.create(1, "osdo");
      Apply(node, Osd(R"json({"enable":true,"elements":[{"type":"ai"}]})json"));
      AiResult empty;
      empty.ts_ms = 1;
      Check(!node.draw_once(f.fb, &empty), "O11 空 boxes → 返回 false");
      Check(std::memcmp(before.data(), f.buf.data(), f.buf.size()) == 0,
            "O11 空 boxes → 帧不变");
    }

    // O12 一个框：框角 = 元素颜色（Y 与色度都写）、框内原值、框外不动
    {
      TestFrame f(64, 40, PixelFormat::FMT_NV12, 16, 128);
      OsdNode node;
      node.create(1, "osdo");
      Apply(node, Osd(R"json({"enable":true,"elements":[
          {"type":"ai","color":"#00FF00","thickness":1}]})json"));
      AiResult r;
      r.ts_ms = 1234;
      DetBox b;
      b.cls = 0;
      b.score = 0.91f;
      b.x = 8;
      b.y = 8;
      b.w = 20;
      b.h = 16;
      r.boxes.push_back(b);

      Check(node.draw_once(f.fb, &r), "O12 有检测结果 → draw_once 返回 true");
      Check(f.Y(8, 8) == green.y && f.U(8, 8) == green.u && f.V(8, 8) == green.v,
            "O12 框左上角 (8,8) = rgb_to_yuv(0,255,0)");
      Check(f.Y(27, 23) == green.y,
            "O12 框右下角 (x+w-1, y+h-1) 同色（几何与 DetBox 一致）");
      Check(f.Y(18, 16) == 16, "O12 框内像素保持原值（空心框没填满）");
      Check(f.Y(2, 2) == 16, "O12 框外像素保持原值");
      Check(node.ai_box_total() == 1, "O12 ai_box_total=1");
    }

    // O13 多个框：每个都画，计数按框累加（实跑诊断行靠这个数）
    {
      TestFrame f(64, 40, PixelFormat::FMT_NV12, 16, 128);
      OsdNode node;
      node.create(1, "osdo");
      Apply(node, Osd(R"json({"enable":true,"elements":[
          {"type":"ai","color":"#00FF00","thickness":1,"label":"none"}]})json"));
      AiResult r;
      for (int i = 0; i < 3; ++i)
      {
        DetBox b;
        b.cls = i;
        b.score = 0.5f;
        b.x = 4 + i * 16;
        b.y = 4;
        b.w = 12;
        b.h = 12;
        r.boxes.push_back(b);
      }
      Check(node.draw_once(f.fb, &r), "O13 三个框 → 都画上了");
      Check(f.Y(4, 4) == green.y && f.Y(20, 4) == green.y && f.Y(36, 4) == green.y,
            "O13 三个框的左上角都是指定颜色");
      Check(node.ai_box_total() == 3, "O13 ai_box_total=3（按框累加）");
      node.draw_once(f.fb, &r); // 第二帧再来一遍
      Check(node.ai_box_total() == 6, "O13 再画一帧 → 累计 6（跨帧累加）");
    }

    // O14 越界框：裁剪后照画不崩（裁剪是 FrameDrawer 的职责，OSD 不自己判断）
    {
      TestFrame f(32, 16, PixelFormat::FMT_NV12, 16, 128);
      OsdNode node;
      node.create(1, "osdo");
      Apply(node, Osd(R"json({"enable":true,"elements":[
          {"type":"ai","color":"#00FF00","thickness":1,"label":"none"}]})json"));
      AiResult r;
      DetBox b;
      b.cls = 0;
      b.score = 0.7f;
      b.x = -4; // 左上角在帧外
      b.y = -4;
      b.w = 20;
      b.h = 20;
      r.boxes.push_back(b);
      Check(node.draw_once(f.fb, &r), "O14 越界框 → 仍返回 true（裁剪后画边缘）");
      Check(f.Y(0, 0) == green.y, "O14 帧内可见部分被画上（(0,0) 上色）");
    }

    // O15 关掉 ai 元素后再喂检测结果：一个像素都不许动（enable 语义要一致）
    {
      TestFrame f(64, 40, PixelFormat::FMT_NV12, 16, 128);
      OsdNode node;
      node.create(1, "osdo");
      Apply(node, Osd(R"json({"enable":true,"elements":[
          {"type":"ai","enable":false,"color":"#00FF00"}]})json"));
      AiResult r;
      DetBox b;
      b.cls = 0;
      b.score = 0.9f;
      b.x = 8;
      b.y = 8;
      b.w = 16;
      b.h = 16;
      r.boxes.push_back(b);
      const std::vector<uint8_t> before = f.buf;
      Check(!node.draw_once(f.fb, &r), "O15 ai 元素 enable=false → 返回 false");
      Check(std::memcmp(before.data(), f.buf.data(), f.buf.size()) == 0,
            "O15 ai 元素 enable=false → 帧不变");
    }
  }

  std::cout << "\n===== 汇总 =====" << std::endl;

  if (g_fail == 0)
  {
    std::cout << "T9 OSD: ALL PASS" << std::endl;
    return 0;
  }
  std::cout << "T9 OSD: FAIL=" << g_fail << std::endl;
  return 1;
}
