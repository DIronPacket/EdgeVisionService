#include "osd_rga.h"

#include <cstddef>
#include <cstdio>
#include <cstring> // im2d.h 用 memset 却没包含 <string.h>（gcc 11 下会直接报未声明）

// RGA 头只出现在这个编译单元里（pimpl 的用途，见 osd_rga.h 文件头）
#ifdef EVS_ENABLE_RGA
#include "rockchip/im2d.h"
#include "rockchip/rga.h"
#endif

namespace
{

#ifdef EVS_ENABLE_RGA

const char *StatusText(IM_STATUS st)
{
  switch (st)
  {
  case IM_STATUS_SUCCESS: return "IM_STATUS_SUCCESS";
  case IM_STATUS_NOERROR: return "IM_STATUS_NOERROR";
  case IM_STATUS_FAILED: return "IM_STATUS_FAILED(EIO/驱动失败)";
  case IM_STATUS_INVALID_PARAM: return "IM_STATUS_INVALID_PARAM";
  case IM_STATUS_NOT_SUPPORTED: return "IM_STATUS_NOT_SUPPORTED";
  case IM_STATUS_OUT_OF_MEMORY: return "IM_STATUS_OUT_OF_MEMORY";
  case IM_STATUS_ERROR_VERSION: return "IM_STATUS_ERROR_VERSION(头/库版本不匹配)";
  default: return imStrError(st);
  }
}

bool Ok(IM_STATUS st)
{
  return st == IM_STATUS_SUCCESS || st == IM_STATUS_NOERROR;
}

#endif // EVS_ENABLE_RGA

} // namespace

// ============================================================
// pimpl：把 ready / backend / last_error 与 im2d 类型放在一起
// ============================================================
struct OsdRga::Impl
{
  bool ready = false;
  const char *backend = "cpu(no-rga)";
  std::string err;
};

OsdRga::OsdRga() : impl_(new Impl())
{
#ifdef EVS_ENABLE_RGA
  // imcheckHeader 比的是「编译时头版本」与「运行期 .so 版本」：不匹配时任何
  // im2d 调用都会返回 IM_STATUS_ERROR_VERSION（花屏/不落像素），所以启动就查。
  const IM_STATUS st = imcheckHeader();
  if (Ok(st))
  {
    impl_->ready = true;
    impl_->backend = "rga";
  }
  else
  {
    impl_->backend = "cpu(version-mismatch)";
    impl_->err = std::string("imcheckHeader: ") + StatusText(st) +
                 "（头文件 RGA_API_VERSION=" RGA_API_VERSION " 与运行期 librga.so 不匹配）";
  }
#endif
}

OsdRga::~OsdRga()
{
  delete impl_;
  impl_ = NULL;
}

bool OsdRga::ready() const { return impl_->ready; }

const char *OsdRga::backend() const { return impl_->backend; }

const std::string &OsdRga::last_error() const { return impl_->err; }

bool OsdRga::crop_to_origin(int src_fd, int src_w, int src_h, int src_stride, int src_x, int src_y,
                            int w, int h, int dst_fd, int dst_w, int dst_h, int dst_stride)
{
#ifndef EVS_ENABLE_RGA
  (void)src_fd; (void)src_w; (void)src_h; (void)src_stride; (void)src_x; (void)src_y;
  (void)w; (void)h; (void)dst_fd; (void)dst_w; (void)dst_h; (void)dst_stride;
  impl_->err = "crop_to_origin: 本构建未启用 RGA（EVS_ENABLE_RGA 未定义）";
  return false;
#else
  if (!impl_->ready)
  {
    impl_->err = "crop_to_origin: RGA 不可用（" + std::string(impl_->backend) + "）";
    return false;
  }
  // NV12 的硬约束：宽高偶数、偏移偶数、stride ≥ 宽（每条都对应一类"画面错半格"）
  if (src_fd < 0 || dst_fd < 0 || w <= 0 || h <= 0 || (w & 1) != 0 || (h & 1) != 0 ||
      src_stride < src_w || dst_stride < dst_w || src_x < 0 || src_y < 0 ||
      src_x + w > src_w || src_y + h > src_h || w > dst_w || h > dst_h)
  {
    char buf[200];
    std::snprintf(buf, sizeof(buf),
                  "crop_to_origin: 参数越界（fd %d→%d，src(%d,%d %dx%d) 取自 %dx%d，dst %dx%d）",
                  src_fd, dst_fd, src_x, src_y, w, h, src_w, src_h, dst_w, dst_h);
    impl_->err = buf;
    return false;
  }

  // imcrop 的 rect 只约束**源**，图像落到 dst 原点 —— 正好是第一段要的语义
  rga_buffer_t s = wrapbuffer_fd(src_fd, src_w, src_h, RK_FORMAT_YCbCr_420_SP, src_stride, src_h);
  rga_buffer_t d = wrapbuffer_fd(dst_fd, dst_w, dst_h, RK_FORMAT_YCbCr_420_SP, dst_stride, dst_h);
  im_rect rect = {src_x, src_y, w, h};

  const IM_STATUS st = imcrop(s, d, rect);
  if (!Ok(st))
  {
    impl_->err = std::string("imcrop: ") + StatusText(st);
    return false;
  }
  return true;
#endif
}

bool OsdRga::paste_from_origin(int src_fd, int src_w, int src_h, int src_stride, int w, int h,
                               int dst_fd, int dst_w, int dst_h, int dst_stride, int dst_x,
                               int dst_y)
{
#ifndef EVS_ENABLE_RGA
  (void)src_fd; (void)src_w; (void)src_h; (void)src_stride; (void)w; (void)h;
  (void)dst_fd; (void)dst_w; (void)dst_h; (void)dst_stride; (void)dst_x; (void)dst_y;
  impl_->err = "paste_from_origin: 本构建未启用 RGA（EVS_ENABLE_RGA 未定义）";
  return false;
#else
  if (!impl_->ready)
  {
    impl_->err = "paste_from_origin: RGA 不可用（" + std::string(impl_->backend) + "）";
    return false;
  }
  // 目标必须整体落在帧内：RGA 不做裁剪，越界会写到别的内存上（比 CPU 路径危险得多），
  // 所以越界一律交给调用方回退 CPU（CPU 路径本来就会按可见区裁）。
  if (src_fd < 0 || dst_fd < 0 || w <= 0 || h <= 0 || (w & 1) != 0 || (h & 1) != 0 ||
      src_stride < src_w || dst_stride < dst_w || dst_x < 0 || dst_y < 0 ||
      dst_x + w > dst_w || dst_y + h > dst_h || w > src_w || h > src_h)
  {
    char buf[200];
    std::snprintf(buf, sizeof(buf),
                  "paste_from_origin: 参数越界（dst(%d,%d %dx%d) 放进 %dx%d，src %dx%d）",
                  dst_x, dst_y, w, h, dst_w, dst_h, src_w, src_h);
    impl_->err = buf;
    return false;
  }

  // imcrop 只能"裁到原点"，目标偏移必须用 improcess（srect / drect 独立）。
  // 探针实测这条路径在 DRM 池块上可用且像素一致（TESTLOG §5.39）。
  rga_buffer_t s = wrapbuffer_fd(src_fd, src_w, src_h, RK_FORMAT_YCbCr_420_SP, src_stride, src_h);
  rga_buffer_t d = wrapbuffer_fd(dst_fd, dst_w, dst_h, RK_FORMAT_YCbCr_420_SP, dst_stride, dst_h);
  im_rect srect = {0, 0, w, h};
  im_rect drect = {dst_x, dst_y, w, h};
  im_rect none = {0, 0, 0, 0};

  const IM_STATUS st =
      improcess(s, d, rga_buffer_t(), srect, drect, none, -1, NULL, NULL, IM_SYNC);
  if (!Ok(st))
  {
    impl_->err = std::string("improcess: ") + StatusText(st);
    return false;
  }
  return true;
#endif
}
