#ifndef OSD_AI_DRAW_H
#define OSD_AI_DRAW_H

// ============================================================
// OSD 动态元素（M2-2）：把「AI 检测结果」画成框 + 标签文字
//
// 为什么单独一个文件（而不是塞进 module_osd.cpp）：
//   ① 遍历检测框 + 标签排版是**纯函数**（输入 AiResult + 样式，输出像素），
//      与节点生命周期 / 参数对象 / 热更全都无关 —— 拆出来才能被 T9 直接
//      单测（不需要起线程、不需要内存池、不需要 OsdNode 实例）；
//   ② module_osd.cpp 已经有 870 行（画框 / 十字 / PiP 两段式 / 热更），
//      再塞 20 框 × 标签的排版逻辑会让"叠加节点"这个词失去可读性。
//
// 分工（与 S1~S5 一致，不写第二套绘图代码）：
//   · 框体像素 → pre::FrameDrawer::draw_box（T9 J 段 47 项已验：裁剪 / 色度 / 半透明）
//   · 标签文字 → pre::OsdRenderer::draw_text / draw_banner（UTF-8 / 换行 / 底条）
//   本文件只做「数据 → 调用」的翻译，一行 YUV 赋值都没有。
//
// 坐标系：DetBox 的 x/y/w/h 已经是**结果对应那一帧的源分辨率像素**
//   （DESIGN_AI §6.1：反 letterbox 在 ai 内部完成）。OSD 处理的就是同一块
//   上的同一帧，所以坐标可以直接用，不做任何缩放。
//   ⚠️ 若把 osd 放在与 ai 不同的缩放分支上（未来子码流 M2-3），两者看到的
//   帧尺寸不同，坐标必须按比例换算 —— 那时是"上游要给两套坐标"，不是这里猜。
//
// 字体不可用是**正常分支**（默认构建不带 FreeType 或没配 font.path）：
//   只画框、标签跳过，不报错、不影响同帧其它元素（与 track 元素同语义）。
// ============================================================

#include <string>

#include "ai_types.h"       // DetBox / AiResult（纯数据，无 rknn / 无内存池依赖）
#include "frame_drawer.h"   // pre::FrameDrawer（画框）
#include "osd_renderer.h"   // pre::OsdRenderer（写标签）
#include "preprocess_define.h"

// COCO 80 类名（yolov8n 就是 COCO 预训练，DESIGN_AI §1.3）。
//   cls 越界（负数 / >=80）→ 返回 "cls<N>"，不返回 NULL：
//   调用方（标签拼接）永远拿到一个可打印的字符串。
const char *OsdAiClassName(int cls);

// 标签文本（纯字符串，无字体也能调用 —— T9 就是靠这一点在无字体环境断言内容）
//   mode 0 = ""（不画标签）
//   mode 1 = "person"
//   mode 2 = "person 0.87"
//   mode 3 = "0.87"
// 其它值按 mode 0 处理（解析期已经挡掉，这里是防御性兜底）。
std::string OsdAiLabelText(const DetBox &b, int label_mode);

// 绘制样式：从 OsdElement 摘出来的**纯值**。
//   为什么不直接传 OsdElement：绘制层不该认识"参数模型"（id / enable / rect
//   这些字段对它没有意义），传一个最小结构体也便于 T9 直接构造。
struct OsdAiStyle
{
  pre::YuvColor color;            // 框颜色
  uint8_t alpha = 255;            // 整体不透明度（255 = 覆盖）
  int thickness = 2;              // 线宽（像素）
  bool filled = false;            // true = 实心框（隐私遮挡式）
  int label_mode = 2;             // 见 OsdAiLabelText
  int max_labels = 10;            // 最多给前 N 个框画标签（框本身全画）
  int scale = 1;                  // 标签文字放大倍数
  bool draw_bg = true;            // 标签是否铺底块（暗背景下更好读）
  pre::YuvColor bg_color;         // 底块颜色（默认黑）
  uint8_t bg_alpha = 255;         // 底块不透明度
  int padding = 4;                // 底块外扩 / 标签与框的间距

  OsdAiStyle() : bg_color(pre::YuvColor(16, 128, 128)) {}
};

// 把 ai.boxes 全部画到 fb 上，返回**真正画上的框数**（0 = 没有框 / 全部在帧外）。
//   · 一个框都没画成时返回 0，调用方据此判断"本元素没产出"（不影响其它元素）；
//   · 标签最多 max_labels 个（前 N 个框），框本身不做数量限制（ai 侧 max_det 已限）；
//   · 不写日志、不分配帧内存（符合 HANDOFF §2.4：只往已有内存里写）。
int OsdAiDraw(FrameBuffer &fb, const AiResult &ai, const OsdAiStyle &st,
              pre::FrameDrawer &drawer, pre::OsdRenderer &text);

#endif // OSD_AI_DRAW_H
