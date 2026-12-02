#include "frame_drawer.h"

#include <cstdio>

namespace pre
{

namespace
{

// 单通道整数线性混合：(fg*a + bg*(255-a) + 127) / 255
// 用整数写法规避浮点与 -ffast-math 的舍入差异；a=255 时恰好等于 fg。
inline uint8_t BlendU8(uint8_t bg, uint8_t fg, uint8_t a)
{
  return static_cast<uint8_t>((static_cast<int>(fg) * a +
                              static_cast<int>(bg) * (255 - a) + 127) /
                             255);
}

// 区间夹取（项目里没引 <algorithm> 的习惯，这里就地写）
inline int Clampi(int v, int lo, int hi)
{
  if (v < lo)
    return lo;
  if (v > hi)
    return hi;
  return v;
}

// YUV(BT.601 有限范围) → RGB，rgb_to_yuv 的逆运算。
// 只有 BGR888 目标帧用得到（YUV 帧上直接写 Y/U/V，不需要来回转）。
void YuvToBgr(const YuvColor &c, uint8_t *b, uint8_t *g, uint8_t *r)
{
  const float fy = 1.164f * (static_cast<float>(c.y) - 16.0f);
  const float fu = static_cast<float>(c.u) - 128.0f;
  const float fv = static_cast<float>(c.v) - 128.0f;

  float fr = fy + 1.596f * fv;
  float fg = fy - 0.391f * fu - 0.813f * fv;
  float fb = fy + 2.018f * fu;

  if (fr < 0.0f) fr = 0.0f;
  if (fr > 255.0f) fr = 255.0f;
  if (fg < 0.0f) fg = 0.0f;
  if (fg > 255.0f) fg = 255.0f;
  if (fb < 0.0f) fb = 0.0f;
  if (fb > 255.0f) fb = 255.0f;

  *b = static_cast<uint8_t>(fb + 0.5f);
  *g = static_cast<uint8_t>(fg + 0.5f);
  *r = static_cast<uint8_t>(fr + 0.5f);
}

} // namespace

// ==========================================
// RGB -> YUV(BT.601 有限范围)
//   Y =  0.257R + 0.504G + 0.098B + 16
//   U = -0.148R - 0.291G + 0.439B + 128
//   V =  0.439R - 0.368G - 0.071B + 128
// 用于"调用方按 RGB 描述颜色"的场景；帧内已有 YUV 时直接填 YuvColor 更省事。
// ==========================================
YuvColor FrameDrawer::rgb_to_yuv(uint8_t r, uint8_t g, uint8_t b)
{
  const float fr = static_cast<float>(r);
  const float fg = static_cast<float>(g);
  const float fb = static_cast<float>(b);

  float fy = 0.257f * fr + 0.504f * fg + 0.098f * fb + 16.0f;
  float fu = -0.148f * fr - 0.291f * fg + 0.439f * fb + 128.0f;
  float fv = 0.439f * fr - 0.368f * fg - 0.071f * fb + 128.0f;

  // 截断到 0~255，避免溢出回绕出现花点
  if (fy < 0.0f) fy = 0.0f;
  if (fy > 255.0f) fy = 255.0f;
  if (fu < 0.0f) fu = 0.0f;
  if (fu > 255.0f) fu = 255.0f;
  if (fv < 0.0f) fv = 0.0f;
  if (fv > 255.0f) fv = 255.0f;

  return YuvColor(static_cast<uint8_t>(fy + 0.5f), static_cast<uint8_t>(fu + 0.5f),
                  static_cast<uint8_t>(fv + 0.5f));
}

// ==========================================
// 定位 (x,y) 处的 Y 与色度指针
//
// 色度共享规则（写实现时必须和这里保持一致）：
//   NV12    ：2x2 像素共享一对 UV（交错存放，u=uv[0] v=uv[1]）
//   YUV420P ：2x2 像素共享，U、V 各自独立平面
//   YUV422P ：2x1 像素共享（水平 1/2，垂直不共享）
//   BGR888  ：没有独立色度平面，返回 false，调用方需按 3 字节/像素单独处理
//
// 已知坑：FrameBuffer::BindDataPointers 对 FMT_YUV422 的 data[2] 偏移用的是
// YUV420P 的算法，比真实 U 平面小一半；接真实 YUV422 数据前先确认上游布局。
// ==========================================
bool FrameDrawer::locate_pixel(FrameBuffer &dst, int x, int y, uint8_t **y_out,
                               uint8_t **u_out, uint8_t **v_out)
{
  if (!y_out || !dst.data[0])
    return false;
  *y_out = nullptr;
  if (u_out)
    *u_out = nullptr;
  if (v_out)
    *v_out = nullptr;

  if (x < 0 || y < 0 || x >= dst.width || y >= dst.height)
    return false;
  if (dst.stride[0] < dst.width)
    return false;

  switch (dst.fmt)
  {
  case PixelFormat::FMT_NV12:
  {
    if (!dst.data[1])
      return false;
    *y_out = dst.data[0] + static_cast<size_t>(y) * dst.stride[0] + x;
    const int cx = x & ~1; // 偶数对齐到色度对起点
    const int cy = y & ~1;
    uint8_t *uv = dst.data[1] + static_cast<size_t>(cy / 2) * dst.stride[1] + cx;
    if (u_out)
      *u_out = uv;
    if (v_out)
      *v_out = uv + 1;
    return true;
  }

  case PixelFormat::FMT_YUV420P:
  {
    if (!dst.data[1] || !dst.data[2])
      return false;
    *y_out = dst.data[0] + static_cast<size_t>(y) * dst.stride[0] + x;
    const int cx = x / 2;
    const int cy = y / 2;
    if (u_out)
      *u_out = dst.data[1] + static_cast<size_t>(cy) * dst.stride[1] + cx;
    if (v_out)
      *v_out = dst.data[2] + static_cast<size_t>(cy) * dst.stride[2] + cx;
    return true;
  }

  case PixelFormat::FMT_YUV422:
  {
    if (!dst.data[1] || !dst.data[2])
      return false;
    *y_out = dst.data[0] + static_cast<size_t>(y) * dst.stride[0] + x;
    const int cx = x / 2;
    if (u_out)
      *u_out = dst.data[1] + static_cast<size_t>(y) * dst.stride[1] + cx;
    if (v_out)
      *v_out = dst.data[2] + static_cast<size_t>(y) * dst.stride[2] + cx;
    return true;
  }

  default:
    return false; // BGR888 无独立色度平面
  }
}

// ==========================================
// 绘图实现（2026-12-02 S2 填实）
//
// 统一要求（改实现时不要破坏）：
//   - 越界一律裁剪而不是报错（字幕/画框贴边很常见）；
//   - 写 YUV 时必须同时写对应色度，否则画出来的框只有亮度变化、看着发灰；
//   - BGR888 目标单独走"3 字节/像素 + YUV→RGB"分支，不走 locate_pixel；
//   - 逐帧路径不许 printf / 不分配内存 / 不改 data_size（元数据归上游管）。
//
// 色度的现实约束：NV12 / YUV420P / YUV422P 的 UV 都是"多像素共享一对"
// （4:2:0 = 2x2，4:2:2 = 2x1），所以：
//   - 不透明填充：逐行整段写，同单元重复写同值幂等（fill_span 内按单元推进）；
//   - 半透明绘制：**单元优先遍历**（外层 cy/cx，内层单元内的像素），
//     亮度逐点混合、色度每单元只混一次。若按行优先逐像素混 UV，
//     同一单元会被复合 alpha 2~4 次 —— alpha=128 的遮挡块明显偏深，
//     这是 S2 回归里实测到的坑（T9 J7；U 应有 109，逐像素混出来是 96）。
// ==========================================

PreStatus FrameDrawer::draw_box(FrameBuffer &dst, const BoxStyle &box)
{
  if (!dst.data[0] || dst.width <= 0 || dst.height <= 0)
    return PreStatus::ERR_INVALID_ARG;

  const int bytes_per_px = (dst.fmt == PixelFormat::FMT_BGR888) ? 3 : 1;
  if (dst.stride[0] < dst.width * bytes_per_px)
    return PreStatus::ERR_INVALID_ARG;

  // 1) 与帧求交集；交集为空直接成功返回（贴边/花在帧外都是正常业务）
  const int x0 = Clampi(box.rect.x, 0, dst.width);
  const int y0 = Clampi(box.rect.y, 0, dst.height);
  const int x1 = Clampi(box.rect.x + box.rect.w, 0, dst.width);
  const int y1 = Clampi(box.rect.y + box.rect.h, 0, dst.height);
  if (x1 <= x0 || y1 <= y0)
    return PreStatus::OK;

  const int w = x1 - x0;
  const int h = y1 - y0;

  // 2) 线宽归一：<=0 按 1 处理（画个"最细的框"，比静默不画更好排查）；
  //    线宽 >= 一半时改成实心 —— 否则四边互相覆盖，画出来是空心块，与调用方预期相反。
  int t = box.thickness > 0 ? box.thickness : 1;
  const bool solid = box.filled || (2 * t >= w) || (2 * t >= h);

  // 3) 不透明：逐行整段填充（fill_span 内部按色度单元写，重复写同值幂等，最快）
  if (box.alpha >= 255)
  {
    for (int y = y0; y < y1; ++y)
    {
      if (solid || (y - y0) < t || (y1 - 1 - y) < t)
      {
        // 上边 / 下边（或实心）：整行
        fill_span(dst, x0, y, w, box.color);
        continue;
      }
      // 中间行：左边 t 列 + 右边 t 列（宽度不足的情况已由 solid 分支兜住）
      fill_span(dst, x0, y, t, box.color);
      const int right_x = (x1 - t > x0 + t) ? (x1 - t) : (x0 + t);
      fill_span(dst, right_x, y, x1 - right_x, box.color);
    }
    return PreStatus::OK;
  }

  // 4) 半透明：色度单元优先遍历
  //    外层走单元（cy/cx 各自对齐到偶数）→ 一个单元的 UV 必然只写一次；
  //    内层只走落在框内的像素（最多 2x2 个）→ 亮度逐点混合，互不影响。
  for (int cy = (y0 & ~1); cy <= ((y1 - 1) & ~1); cy += 2)
  {
    const int py_begin = (cy > y0) ? cy : y0;
    const int py_end = ((cy + 2) < y1) ? (cy + 2) : y1;

    for (int cx = (x0 & ~1); cx <= ((x1 - 1) & ~1); cx += 2)
    {
      const int px_begin = (cx > x0) ? cx : x0;
      const int px_end = ((cx + 2) < x1) ? (cx + 2) : x1;

      bool touched = false;
      for (int y = py_begin; y < py_end; ++y)
      {
        for (int x = px_begin; x < px_end; ++x)
        {
          // 空心框只有四边带属于本框；实心则整块
          if (!solid && (y - y0) >= t && (y1 - 1 - y) >= t && (x - x0) >= t &&
              (x1 - 1 - x) >= t)
            continue;
          put_pixel(dst, x, y, box.color, box.alpha);
          touched = true;
        }
      }
      // 单元里只要有一个像素属于本框，就给这个单元混一次色度
      if (touched)
        put_chroma(dst, cx, cy, box.color, box.alpha);
    }
  }
  return PreStatus::OK;
}

PreStatus FrameDrawer::blit(FrameBuffer &dst, const BlitParam &param)
{
  if (!param.src || param.src_width <= 0 || param.src_height <= 0)
    return PreStatus::ERR_INVALID_ARG;
  if (!dst.data[0] || dst.width <= 0 || dst.height <= 0)
    return PreStatus::ERR_INVALID_ARG;

  const int bytes_per_src_px = (param.src_fmt == BlitFormat::MASK8) ? 1 : 4;
  const int src_stride = (param.src_stride > 0)
                             ? param.src_stride
                             : param.src_width * bytes_per_src_px;
  if (src_stride < param.src_width * bytes_per_src_px)
    return PreStatus::ERR_INVALID_ARG;

  // 1) 目标区域：w/h<=0 时按源尺寸贴在 (x,y)
  const int dw = (param.dst_rect.w > 0) ? param.dst_rect.w : param.src_width;
  const int dh = (param.dst_rect.h > 0) ? param.dst_rect.h : param.src_height;
  const int dx = param.dst_rect.x;
  const int dy = param.dst_rect.y;

  const int x0 = Clampi(dx, 0, dst.width);
  const int y0 = Clampi(dy, 0, dst.height);
  const int x1 = Clampi(dx + dw, 0, dst.width);
  const int y1 = Clampi(dy + dh, 0, dst.height);
  if (x1 <= x0 || y1 <= y0)
    return PreStatus::OK;

  // 2) 色度单元优先遍历（理由同 draw_box）：外层 cy/cx，内层单元内像素。
  for (int cy = (y0 & ~1); cy <= ((y1 - 1) & ~1); cy += 2)
  {
    const int py_begin = (cy > y0) ? cy : y0;
    const int py_end = ((cy + 2) < y1) ? (cy + 2) : y1;

    for (int cx = (x0 & ~1); cx <= ((x1 - 1) & ~1); cx += 2)
    {
      const int px_begin = (cx > x0) ? cx : x0;
      const int px_end = ((cx + 2) < x1) ? (cx + 2) : x1;

      // 单元色度取"本单元第一个被画到的像素"的颜色/透明度：
      // RGBA 源同一单元内颜色可能不同，但 UV 只有一份，取首像素是可预期的近似
      YuvColor cell_color = param.color;
      uint8_t cell_alpha = 0;
      bool touched = false;

      for (int y = py_begin; y < py_end; ++y)
      {
        // 3) 整数最近邻：反向映射，保证每个目标像素都能落到源图内（不插值）
        int sy = static_cast<int>((static_cast<long long>(y - dy) * param.src_height) / dh);
        sy = Clampi(sy, 0, param.src_height - 1);
        const uint8_t *srow = param.src + static_cast<size_t>(sy) * src_stride;

        for (int x = px_begin; x < px_end; ++x)
        {
          int sx = static_cast<int>((static_cast<long long>(x - dx) * param.src_width) / dw);
          sx = Clampi(sx, 0, param.src_width - 1);

          YuvColor fg = param.color;
          int src_alpha = 0;

          if (param.src_fmt == BlitFormat::MASK8)
          {
            // 掩码值 = 覆盖度；前景色由调用方给（字形位图就是这里进来的）
            src_alpha = srow[sx];
          }
          else
          {
            const uint8_t *p = srow + static_cast<size_t>(sx) * 4;
            uint8_t r = 0, g = 0, b = 0;
            if (param.src_fmt == BlitFormat::RGBA8888)
            {
              r = p[0];
              g = p[1];
              b = p[2];
            }
            else // BGRA8888
            {
              b = p[0];
              g = p[1];
              r = p[2];
            }
            src_alpha = p[3];
            // RGBA 源逐像素换算：图标/贴图是小图，代价可接受；大图请先转 YUV 再用 MASK8
            fg = rgb_to_yuv(r, g, b);
          }

          // 4) 源 alpha × 调用方整体 alpha
          const int alpha = (src_alpha * static_cast<int>(param.alpha) + 127) / 255;
          if (alpha <= 0)
            continue;

          uint8_t use_alpha = static_cast<uint8_t>(alpha);
          if (!param.blend)
          {
            // 速度优先的硬边贴图：过半才画，画就画成不透明（遮住底下的压缩噪声）
            if (alpha < 128)
              continue;
            use_alpha = 255;
          }

          put_pixel(dst, x, y, fg, use_alpha);
          if (!touched)
          {
            touched = true;
            cell_color = fg;
            cell_alpha = use_alpha;
          }
        }
      }

      if (touched)
        put_chroma(dst, cx, cy, cell_color, cell_alpha);
    }
  }
  return PreStatus::OK;
}

PreStatus FrameDrawer::snapshot(const FrameBuffer &src, FrameBuffer &dst, PixelFormat out_fmt)
{
  (void)src;
  (void)dst;
  (void)out_fmt;
  // TODO:
  //   1) 校验 dst.data[0] 非空、dst.fmt == out_fmt、dst 宽高 == src 宽高；
  //   2) out_fmt == src.fmt：逐平面逐行 memcpy（各自 stride 可能不同）；
  //   3) 否则复用 FrameConverter::convert() 做格式转换（注意它当前也是占位实现）；
  //   4) 成功后对齐 dst.timestamp_ms = src.timestamp_ms、dst.data_size；
  //   5) 本函数不分配内存：dst 的 buffer 由调用方（一般是内存池另一块）准备。
  return PreStatus::ERR_NOT_IMPL;
}

PreStatus FrameDrawer::save_snapshot(const FrameBuffer &src, const std::string &bmp_path)
{
  (void)src;
  (void)bmp_path;
  // TODO:
  //   1) 内部准备一个 BGR888 的临时 FrameBuffer（Allocate 或栈上 vector），
  //      调 snapshot(src, tmp, PixelFormat::FMT_BGR888) 得到 BGR 数据；
  //   2) 写 24bit BMP：14 字节文件头 + 40 字节信息头，像素数据按行倒序、
  //      每行按 4 字节对齐补齐（bfOffBits / biSizeImage 要按补齐后算）；
  //   3) 用 fopen/fwrite，失败返回 ERR_IO 并关闭句柄；
  //   4) 落盘命名建议带时间戳，由调用方拼路径（本函数不管命名）。
  return PreStatus::ERR_NOT_IMPL;
}

// ==========================================
// 水平填充：Y 平面逐点写，色度按"被覆盖到的色度单元"写
//
// 为什么不像逐像素那样写 UV：同一单元被写多次时值必须一致，否则相邻像素的
// 色度会跳（画面上表现为花边）。这里每个单元只写一次，天然一致。
// ==========================================
PreStatus FrameDrawer::fill_span(FrameBuffer &dst, int x, int y, int len,
                                 const YuvColor &color)
{
  if (len <= 0)
    return PreStatus::OK; // 空区间不算错误（裁剪后的常见结果）
  if (!dst.data[0] || dst.width <= 0 || dst.height <= 0)
    return PreStatus::ERR_INVALID_ARG;

  if (y < 0 || y >= dst.height)
    return PreStatus::OK;

  const int x0 = Clampi(x, 0, dst.width);
  const int x1 = Clampi(x + len, 0, dst.width);
  if (x1 <= x0)
    return PreStatus::OK;

  // ---- BGR888：3 字节/像素 ----
  if (dst.fmt == PixelFormat::FMT_BGR888)
  {
    if (dst.stride[0] < dst.width * 3)
      return PreStatus::ERR_INVALID_ARG;
    uint8_t b = 0, g = 0, r = 0;
    YuvToBgr(color, &b, &g, &r);
    uint8_t *row = dst.data[0] + static_cast<size_t>(y) * dst.stride[0];
    for (int i = x0; i < x1; ++i)
    {
      uint8_t *p = row + static_cast<size_t>(i) * 3;
      p[0] = b;
      p[1] = g;
      p[2] = r;
    }
    return PreStatus::OK;
  }

  // ---- YUV 家族：先写 Y ----
  if (dst.stride[0] < dst.width)
    return PreStatus::ERR_INVALID_ARG;
  if (!dst.data[1])
    return PreStatus::ERR_INVALID_ARG;

  uint8_t *yrow = dst.data[0] + static_cast<size_t>(y) * dst.stride[0];
  for (int i = x0; i < x1; ++i)
    yrow[i] = color.y;

  // 覆盖到的色度单元：起点向下取偶、终点向下取偶（每个单元覆盖 2 个亮度像素）
  const int cu_first = x0 & ~1;
  const int cu_last = (x1 - 1) & ~1;

  switch (dst.fmt)
  {
  case PixelFormat::FMT_NV12:
  {
    uint8_t *uv_row = dst.data[1] + static_cast<size_t>(y / 2) * dst.stride[1];
    for (int cx = cu_first; cx <= cu_last; cx += 2)
    {
      if (cx + 1 >= dst.stride[1])
        break; // 奇数宽度时最后一个单元可能只有一半，宁可不写也不越界
      uv_row[cx] = color.u;
      uv_row[cx + 1] = color.v;
    }
    return PreStatus::OK;
  }

  case PixelFormat::FMT_YUV420P:
  {
    if (!dst.data[2])
      return PreStatus::ERR_INVALID_ARG;
    uint8_t *u_row = dst.data[1] + static_cast<size_t>(y / 2) * dst.stride[1];
    uint8_t *v_row = dst.data[2] + static_cast<size_t>(y / 2) * dst.stride[2];
    for (int cx = cu_first; cx <= cu_last; cx += 2)
    {
      const int ci = cx / 2;
      if (ci >= dst.stride[1])
        break;
      u_row[ci] = color.u;
      v_row[ci] = color.v;
    }
    return PreStatus::OK;
  }

  case PixelFormat::FMT_YUV422:
  {
    if (!dst.data[2])
      return PreStatus::ERR_INVALID_ARG;
    uint8_t *u_row = dst.data[1] + static_cast<size_t>(y) * dst.stride[1];
    uint8_t *v_row = dst.data[2] + static_cast<size_t>(y) * dst.stride[2];
    for (int cx = cu_first; cx <= cu_last; cx += 2)
    {
      const int ci = cx / 2;
      if (ci >= dst.stride[1])
        break;
      u_row[ci] = color.u;
      v_row[ci] = color.v;
    }
    return PreStatus::OK;
  }

  default:
    return PreStatus::ERR_UNSUPPORTED_FMT;
  }
}

// ==========================================
// 逐像素写：只碰亮度（YUV 目标）或整个像素（BGR888 目标）
//
// 为什么不在这里写色度：4:2:0 的 UV 由 2x2 像素共享，逐像素写会把 alpha 复合
// 2~4 次（alpha=128 填 4x4 块时 U 从应有的 109 一路掉到 96），半透明遮挡块偏深。
// 色度统一由 put_chroma() 按单元写，调用方用"单元优先遍历"保证每单元只调一次。
// ==========================================
void FrameDrawer::put_pixel(FrameBuffer &dst, int x, int y, const YuvColor &color,
                            uint8_t alpha)
{
  if (alpha == 0)
    return;

  if (dst.fmt == PixelFormat::FMT_BGR888)
  {
    if (!dst.data[0] || x < 0 || y < 0 || x >= dst.width || y >= dst.height)
      return;
    if (dst.stride[0] < dst.width * 3)
      return;
    uint8_t b = 0, g = 0, r = 0;
    YuvToBgr(color, &b, &g, &r);
    uint8_t *p = dst.data[0] + static_cast<size_t>(y) * dst.stride[0] +
                 static_cast<size_t>(x) * 3;
    if (alpha >= 255)
    {
      p[0] = b;
      p[1] = g;
      p[2] = r;
      return;
    }
    p[0] = BlendU8(p[0], b, alpha);
    p[1] = BlendU8(p[1], g, alpha);
    p[2] = BlendU8(p[2], r, alpha);
    return;
  }

  uint8_t *yp = nullptr;
  uint8_t *up = nullptr;
  uint8_t *vp = nullptr;
  if (!locate_pixel(dst, x, y, &yp, &up, &vp))
    return; // 越界 / 格式不支持 / 平面缺失：跳过，不猜

  *yp = (alpha >= 255) ? color.y : BlendU8(*yp, color.y, alpha);
}

// ==========================================
// 逐色度单元写：一个单元只写一次（调用方保证）
//   NV12    ：up/vp 指向 uv[cx] 与 uv[cx+1]
//   YUV420P ：up/vp 分别指向 U、V 平面同一位置
//   YUV422P ：同 YUV420P，但按行共享
//   BGR888  ：没有色度平面，直接返回
// 传进来的 (x,y) 只要落在目标单元内即可（内部按共享规则取单元起点）。
// ==========================================
void FrameDrawer::put_chroma(FrameBuffer &dst, int x, int y, const YuvColor &color,
                             uint8_t alpha)
{
  if (alpha == 0)
    return;
  if (dst.fmt == PixelFormat::FMT_BGR888)
    return;

  uint8_t *yp = nullptr;
  uint8_t *up = nullptr;
  uint8_t *vp = nullptr;
  if (!locate_pixel(dst, x, y, &yp, &up, &vp))
    return;

  if (up)
    *up = (alpha >= 255) ? color.u : BlendU8(*up, color.u, alpha);
  if (vp)
    *vp = (alpha >= 255) ? color.v : BlendU8(*vp, color.v, alpha);
}

} // namespace pre

