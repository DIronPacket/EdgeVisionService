#include "ai_preprocess.h"

#include <cstddef>
#include <cstdio>
#include <cstring> // im2d.h 用 memset 却没包含 <string.h>（gcc 11 下会直接报未声明）

// RGA 头只出现在这个编译单元里（pimpl 的用途，见 ai_preprocess.h 文件头）
#ifdef EVS_ENABLE_RGA
#include "rockchip/im2d.h"
#include "rockchip/rga.h"
#endif

namespace {

#ifdef EVS_ENABLE_RGA

const char *StatusText(IM_STATUS st) {
  switch (st) {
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

bool Ok(IM_STATUS st) {
  return st == IM_STATUS_SUCCESS || st == IM_STATUS_NOERROR;
}

#endif // EVS_ENABLE_RGA

} // namespace

// ============================================================
// pimpl：把 ready / backend / err 与 im2d 类型放在一起
// ============================================================
struct AiPreprocess::Impl {
  bool ready = false;
  const char *backend = "cpu(no-rga)";
  std::string err;
};

AiPreprocess::AiPreprocess() : impl_(new Impl()) {
#ifdef EVS_ENABLE_RGA
  // imcheckHeader 比的是「编译时头版本」与「运行期 .so 版本」：不匹配时任何
  // im2d 调用都会返回 IM_STATUS_ERROR_VERSION（花屏 / 不落像素），所以构造就查。
  // 这条自检照抄 module_osd/osd_rga.cpp —— 两处都是"编译链接都正常，一跑就不对"。
  const IM_STATUS st = imcheckHeader();
  if (Ok(st)) {
    impl_->ready = true;
    impl_->backend = "rga";
  } else {
    impl_->backend = "cpu(version-mismatch)";
    impl_->err = std::string("imcheckHeader: ") + StatusText(st) +
                 "（头文件 RGA_API_VERSION=" RGA_API_VERSION
                 " 与运行期 librga.so 不匹配）";
  }
#endif
}

AiPreprocess::~AiPreprocess() {
  delete impl_;
  impl_ = NULL;
}

bool AiPreprocess::ready() const { return impl_->ready; }

const char *AiPreprocess::backend() const { return impl_->backend; }

const std::string &AiPreprocess::last_error() const { return impl_->err; }

bool AiPreprocess::nv12_to_rgb888(int src_fd, int src_w, int src_h, int src_stride,
                                  int dst_fd, int dst_w, int dst_h, int dst_stride,
                                  int dst_x, int dst_y, int dst_rect_w,
                                  int dst_rect_h) {
#ifndef EVS_ENABLE_RGA
  (void)src_fd; (void)src_w; (void)src_h; (void)src_stride;
  (void)dst_fd; (void)dst_w; (void)dst_h; (void)dst_stride;
  (void)dst_x; (void)dst_y; (void)dst_rect_w; (void)dst_rect_h;
  impl_->err = "nv12_to_rgb888: 本构建未启用 RGA（EVS_ENABLE_RGA 未定义）";
  return false;
#else
  if (!impl_->ready) {
    impl_->err = std::string("nv12_to_rgb888: RGA 不可用（") + impl_->backend + "）";
    return false;
  }
  // 参数闸门全部写成"宁可拒绝，不猜"：
  //   · NV12 宽高必须偶数（奇数会错半格色度）；
  //   · src_stride / dst_stride 都是**像素**步长，必须 ≥ 宽；
  //   · 落笔矩形必须落在目标缓冲内、宽高为正偶数（RGA 对奇数宽会错列）。
  // ★ 这里**只校验落笔矩形，不拿它跟源尺寸比大小**（2026-12-06 多路压测修正）：
  //   原来的闸门写的是 `dst_w > src_w || dst_h > src_h` —— 拿的是**整块画布**
  //   （模型输入 640×640）去比源尺寸。letterbox 模式下真正落笔的只有中间那块
  //   （1024×576 源 → 640×360，比源小），可画布高 640 > 源高 576 就被判越界，
  //   于是"任何源高 < 模型输入边长"的通路（ch1~3 的 576）**每帧全部失败**；
  //   ch0 是 1080p（>640）所以单路验收时完全看不出来（BUG_CASES §2.41）。
  //   拉伸模式（letterbox=false）本来就会把 1024×576 拉成 640×640（纵向 1.11×
  //   放大），RGA 支持放大，这属于正常用法，不该拒绝。
  if (src_fd < 0 || dst_fd < 0 || src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0 ||
      (src_w & 1) != 0 || (src_h & 1) != 0 || src_stride < src_w ||
      dst_stride < dst_w || dst_rect_w <= 0 || dst_rect_h <= 0 ||
      (dst_rect_w & 1) != 0 || (dst_rect_h & 1) != 0 || dst_x < 0 || dst_y < 0 ||
      dst_x + dst_rect_w > dst_w || dst_y + dst_rect_h > dst_h) {
    char buf[280];
    std::snprintf(buf, sizeof(buf),
                  "nv12_to_rgb888: 参数越界（fd %d→%d，src %dx%d stride %d，"
                  "dst %dx%d stride %d，rect (%d,%d) %dx%d）",
                  src_fd, dst_fd, src_w, src_h, src_stride, dst_w, dst_h, dst_stride,
                  dst_x, dst_y, dst_rect_w, dst_rect_h);
    impl_->err = buf;
    return false;
  }

  // 一条 improcess 同时做缩放 + NV12→RGB888：srect 是整幅源、drect 是落笔区域。
  // ★ wstride 一律传**像素**数（见头文件里那段实测说明：按字节传会让驱动把
  //   640*3 当成 1920 像素/行，进而要求 3.6 MB 的 dma-buf → EINVAL）。
  // RGA **不会**帮你填 letterbox 的边条（DESIGN_AI §8 坑 4），边条由调用方预填。
  rga_buffer_t s =
      wrapbuffer_fd(src_fd, src_w, src_h, RK_FORMAT_YCbCr_420_SP, src_stride, src_h);
  rga_buffer_t d =
      wrapbuffer_fd(dst_fd, dst_w, dst_h, RK_FORMAT_RGB_888, dst_stride, dst_h);
  im_rect srect = {0, 0, src_w, src_h};
  im_rect drect = {dst_x, dst_y, dst_rect_w, dst_rect_h};
  im_rect none = {0, 0, 0, 0};

  const IM_STATUS st =
      improcess(s, d, rga_buffer_t(), srect, drect, none, -1, NULL, NULL, IM_SYNC);
  if (!Ok(st)) {
    impl_->err = std::string("improcess: ") + StatusText(st);
    return false;
  }
  return true;
#endif
}
