#include "freetype_glyph_source.h"

#include <cstring>
#include <iostream>

// ==========================================
// FreeType 实现位
//
// 未定义 EVS_ENABLE_FREETYPE（默认）时不会 include 任何 freetype 头文件，
// 全部接口退化为"不可用"，保证 install/ 里没有 freetype 的机器也能正常构建。
//
// 坐标口径（与 GlyphBitmap 注释一致）：本框架统一"向下为正"。
//   bearing_x = slot->bitmap_left                   （相对笔位置的右移）
//   bearing_y = ascender - slot->bitmap_top         （字形顶部相对行顶部的下移）
// 即把 (x,y) 当"行矩形左上角"，基线落在 y + ascender 处 —— 同一行里字母与数字
// 的基线因此对齐，不会出现"数字比字母高一截"。
// ==========================================

#ifdef EVS_ENABLE_FREETYPE
#include <ft2build.h>
#include FT_FREETYPE_H
#endif

namespace pre
{

// Impl 的定义放在 .cpp：头文件里只留前置声明，调用方看不到 FT_* 类型。
// 启用 freetype 时在这里持有 FT_Library / FT_Face；未启用时是个空结构。
struct FreeTypeGlyphSource::Impl
{
#ifdef EVS_ENABLE_FREETYPE
  FT_Library library;
  FT_Face face;

  Impl() : library(nullptr), face(nullptr) {}
#else
  Impl() {}
#endif
};

FreeTypeGlyphSource::FreeTypeGlyphSource() : impl_(new Impl()) {}

FreeTypeGlyphSource::~FreeTypeGlyphSource()
{
  unload();
  delete impl_;
  impl_ = nullptr;
}

bool FreeTypeGlyphSource::is_build_enabled()
{
#ifdef EVS_ENABLE_FREETYPE
  return true;
#else
  return false;
#endif
}

// ==========================================
// 加载 ttf/otf 并设置像素字号
// ==========================================
bool FreeTypeGlyphSource::load(const std::string &font_path, int pixel_size)
{
  unload();

#ifndef EVS_ENABLE_FREETYPE
  (void)font_path;
  (void)pixel_size;
  // 明确告警而不是静默失败：调用方一眼能看出是"没编 freetype"还是"字体有问题"
  std::cerr << "[FreeTypeGlyphSource] 当前构建未启用 FreeType（BUILD_FREETYPE_OSD=OFF），"
               "无法加载矢量字体"
            << std::endl;
  return false;
#else
  if (font_path.empty() || pixel_size <= 0)
  {
    std::cerr << "[FreeTypeGlyphSource] 参数非法: path=\"" << font_path
              << "\" size=" << pixel_size << std::endl;
    return false;
  }
  if (!impl_)
    return false;

  if (FT_Init_FreeType(&impl_->library) != 0)
  {
    impl_->library = nullptr;
    std::cerr << "[FreeTypeGlyphSource] FT_Init_FreeType 失败（库版本不匹配？）" << std::endl;
    return false;
  }

  if (FT_New_Face(impl_->library, font_path.c_str(), 0, &impl_->face) != 0)
  {
    impl_->face = nullptr;
    FT_Done_FreeType(impl_->library);
    impl_->library = nullptr;
    std::cerr << "[FreeTypeGlyphSource] 字体打不开或格式不支持: " << font_path << std::endl;
    return false;
  }

  if (FT_Set_Pixel_Sizes(impl_->face, 0, static_cast<FT_UInt>(pixel_size)) != 0)
  {
    std::cerr << "[FreeTypeGlyphSource] 设置字号失败: " << pixel_size << std::endl;
    unload(); // 失败一律回滚到"未就绪"，不留半死状态
    return false;
  }

  pixel_size_ = pixel_size;
  // 只在这里打印一次；逐字形路径不允许有日志（每帧上百次调用会刷屏）
  std::cout << "[FreeTypeGlyphSource] 矢量字体已加载: " << font_path << " 字号 "
            << pixel_size << "（"
            << (impl_->face->family_name ? impl_->face->family_name : "?") << "，行高 "
            << font_height() << "）" << std::endl;
  return true;
#endif
}

void FreeTypeGlyphSource::unload()
{
#ifdef EVS_ENABLE_FREETYPE
  if (impl_)
  {
    // 顺序不能反：先放 face 再放 library（face 依赖 library）
    if (impl_->face)
    {
      FT_Done_Face(impl_->face);
      impl_->face = nullptr;
    }
    if (impl_->library)
    {
      FT_Done_FreeType(impl_->library);
      impl_->library = nullptr;
    }
  }
#endif
  glyph_buf_.clear();
  pixel_size_ = 0;
}

bool FreeTypeGlyphSource::is_ready() const
{
#ifdef EVS_ENABLE_FREETYPE
  return impl_ && impl_->face != nullptr;
#else
  (void)impl_;
  return false;
#endif
}

// 行高：优先用 face->size->metrics.height（含行距，26.6 定点 → 像素）。
// 必须 >= ascender - descender，否则多行文本会叠字。
int FreeTypeGlyphSource::font_height() const
{
#ifdef EVS_ENABLE_FREETYPE
  if (!is_ready())
    return 0;
  const FT_Size_Metrics &m = impl_->face->size->metrics;
  const int h = static_cast<int>(m.height >> 6);
  if (h > 0)
    return h;
  return static_cast<int>((m.ascender - m.descender) >> 6);
#else
  return 0;
#endif
}

int FreeTypeGlyphSource::advance(int codepoint) const
{
#ifdef EVS_ENABLE_FREETYPE
  if (!is_ready())
    return 0;
  if (FT_Load_Char(impl_->face, static_cast<FT_ULong>(codepoint), FT_LOAD_DEFAULT) != 0)
  {
    // 字体里没有该字形：按半个字宽当空白（与点阵字库"缺字照常前进"语义一致）
    return pixel_size_ > 0 ? pixel_size_ / 2 : 0;
  }
  return static_cast<int>(impl_->face->glyph->advance.x >> 6);
#else
  (void)codepoint;
  return 0;
#endif
}

// ==========================================
// 取字形 8bit 覆盖度位图
//
// FT_LOAD_RENDER 渲染的就是 8bit 灰度（antialiased），正好是 FrameDrawer::blit
// 的 MASK8 输入，不需要再转换。
// 坑：bitmap.pitch 对"自底向上"存的行是负数，逐行拷贝必须按 abs(pitch) 走并按
//     行号重排，否则字形上下颠倒 —— 大字号下很显眼，小字号时肉眼几乎看不出来。
// ==========================================
bool FreeTypeGlyphSource::get_glyph(int codepoint, GlyphBitmap &out)
{
#ifdef EVS_ENABLE_FREETYPE
  if (!is_ready())
    return false;

  if (FT_Load_Char(impl_->face, static_cast<FT_ULong>(codepoint), FT_LOAD_RENDER) != 0)
    return false;

  const FT_GlyphSlot slot = impl_->face->glyph;
  const FT_Bitmap &bm = slot->bitmap;
  if (bm.width == 0 || bm.rows == 0 || !bm.buffer)
    return false; // 空格之类没有可见像素：调用方按空白前进

  const size_t row_bytes = static_cast<size_t>(bm.width);
  glyph_buf_.resize(row_bytes * static_cast<size_t>(bm.rows));

  const int pitch = bm.pitch;
  const size_t step = static_cast<size_t>(pitch < 0 ? -pitch : pitch);
  for (unsigned int r = 0; r < bm.rows; ++r)
  {
    const uint8_t *src = (pitch >= 0)
                             ? bm.buffer + static_cast<size_t>(r) * step
                             : bm.buffer + static_cast<size_t>(bm.rows - 1 - r) * step;
    std::memcpy(glyph_buf_.data() + row_bytes * r, src, row_bytes);
  }

  const int ascender = static_cast<int>(impl_->face->size->metrics.ascender >> 6);

  out.pixels = glyph_buf_.data();
  out.width = static_cast<int>(bm.width);
  out.height = static_cast<int>(bm.rows);
  out.pitch = static_cast<int>(row_bytes);
  out.bearing_x = slot->bitmap_left;
  out.bearing_y = ascender - slot->bitmap_top; // 向下为正
  return true;
#else
  (void)codepoint;
  (void)out;
  return false;
#endif
}

} // namespace pre
