#include "rga_interface.h"

#include <cstddef>
#include <cstdio>
#include <cstring> // im2d.h 用 memset 却没包含 <string.h>（gcc 11 下会直接报未声明）

// ★ 全工程**唯一** include RGA 头的地方（本文件只在 rk3588 + BUILD_RGA 时参与编译，
//   见 rga/CMakeLists.txt）。头文件不向外泄漏 im2d 类型 —— 上层只认 rga_interface.h。
#include "rockchip/im2d.h"
#include "rockchip/rga.h"

// ============================================================
// Rockchip 后端（RGA2 / RGA3，走 rockchip/im2d.h 的 im2d API）
//
// 板端实测结论（2026-12-02 S5 / 2026-12-06 P2，TESTLOG §5.39 / §5.65）：
//
//   | 调用 | 语义 | 结果 |
//   | --- | --- | --- |
//   | imcrop(src, dst, rect) | **rect 只是源裁剪框**，图像落到 dst 的 (0,0) | 成功，像素一致 |
//   | improcess(src, dst, {}, srect, drect, {}, …) | 源框与目标框**各自独立** | 成功，像素一致 |
//   | imfill / imblend→NV12 / imcvtcolor NV12↔RGBA | 填充 / 混合 / 跨格式 | 全部 EIO（dma-buf 映射失败，不是参数错）|
//   | blit **YUV420P(I420)** → 任意（源或目标任一侧是它） | 三平面色转 | 全部 EIO：任务被派到 **core[4]（RGA2E）**，dmesg `rga_mm_map_dma_buffer core[4] map dma buffer error! ret[-5]` |
//
//   ★ 后两条 EIO 是**同一个根因**（2026-12-07 查清）：RK3588 上只有 RGA3 那 4 个 core
//     能导 dma-buf，且只吃**半平面 / 打包**格式；三平面（planar YUV420P）与填充/混合类
//     操作被调度到 RGA2E(core 4)，而它在本板映射不了任何 dma-buf（MPP DRM、dma-heap
//     system、system-uncached 三种缓冲实测都一样）→ 一律 EIO。所以
//     `RgaFormat::YUV420P` 在本板**不可用**：mp4 采集的「yuv420p→NV12」只能留 CPU
//     （实测 0.53 ms/帧，比任何折腾都便宜，见 TESTLOG §5.82 / T12 第 ⑦ 段）。
//
//   ★ 关键纠正：设计稿曾写「imcrop 的 rect 同时是源裁剪框与落位」，实测**不是** ——
//     rect 只约束源；落位永远是 dst 原点。所以 PiP 两段式固定成
//     crop_to_origin()（imcrop）+ blit()（improcess，srect/drect 各自独立）。
//
//   ★ `wrapbuffer_fd` 的 wstride/hstride 是**像素**不是字节（DESIGN_AI §8 坑 9）：
//     RGB888 若按字节传（640*3=1920），驱动会以为一行 1920 像素、要求 9 MB 的
//     dma-buf → `RGA_BLIT fail: Invalid argument`。本模块的 RgaImage::stride 一律
//     就是像素，直接透传即可，换算只发生在调用方那一步。
// ============================================================

namespace
{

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

bool Ok(IM_STATUS st) { return st == IM_STATUS_SUCCESS || st == IM_STATUS_NOERROR; }

// RgaFormat → RGA 的 RK_FORMAT_*。返回负数表示本后端不支持这个格式。
int RkFormat(plat::RgaFormat f)
{
  switch (f)
  {
  case plat::RgaFormat::NV12: return RK_FORMAT_YCbCr_420_SP;
  case plat::RgaFormat::YUV420P: return RK_FORMAT_YCbCr_420_P;
  case plat::RgaFormat::YUYV422: return RK_FORMAT_YUYV_422;
  case plat::RgaFormat::RGB888: return RK_FORMAT_RGB_888;
  case plat::RgaFormat::BGR888: return RK_FORMAT_BGR_888;
  default: return -1;
  }
}

// YUV 4:2:0 的色度是 2x2 下采样：宽高与偏移必须是偶数，否则"错半格"（这是驱动
// 行为，不是本模块的洁癖）。RGB 系没有这个约束。
bool Is420(plat::RgaFormat f)
{
  return f == plat::RgaFormat::NV12 || f == plat::RgaFormat::YUV420P;
}

// 打包 4:2:2（YUYV/Y0 U Y1 V）只有水平方向 2:1：约束宽度与水平偏移为偶数，
// 高度不限（与 4:2:0 不同 —— 弄混了会把合法的奇数高画面拒掉）。
bool Is422Packed(plat::RgaFormat f) { return f == plat::RgaFormat::YUYV422; }


class RockchipRga final : public plat::RgaInterface
{
public:
  RockchipRga() : ready_(false), backend_("cpu(no-rga)")
  {
    // imcheckHeader 比的是「编译时头版本」与「运行期 .so 版本」：不匹配时任何
    // im2d 调用都会返回 IM_STATUS_ERROR_VERSION（花屏 / 不落像素），所以构造就查。
    // 这是"编译链接都正常、一跑就不对"的唯一前置自检。
    const IM_STATUS st = imcheckHeader();
    if (Ok(st))
    {
      ready_ = true;
      backend_ = "rga";
    }
    else
    {
      backend_ = "cpu(version-mismatch)";
      err_ = std::string("imcheckHeader: ") + StatusText(st) +
             "（头文件 RGA_API_VERSION=" RGA_API_VERSION
             " 与运行期 librga.so 不匹配）";
    }
  }

  bool ready() const override { return ready_; }

  const char *backend() const override { return backend_; }

  const std::string &last_error() const override { return err_; }

  bool blit(const plat::RgaImage &src, const plat::RgaRect &srect,
            const plat::RgaImage &dst, const plat::RgaRect &drect) override
  {
    std::string why;
    if (!Precheck("blit", src, srect, dst, drect, why))
    {
      err_ = why;
      return false;
    }

    // 一条 improcess 同时做缩放 + 裁剪 + 色转：srect / drect 各自独立。
    rga_buffer_t s = wrapbuffer_fd(src.fd, src.width, src.height, RkFormat(src.fmt),
                                   src.stride, src.height);
    rga_buffer_t d = wrapbuffer_fd(dst.fd, dst.width, dst.height, RkFormat(dst.fmt),
                                   dst.stride, dst.height);
    im_rect sr = {srect.x, srect.y, srect.w, srect.h};
    im_rect dr = {drect.x, drect.y, drect.w, drect.h};
    im_rect none = {0, 0, 0, 0};

    const IM_STATUS st =
        improcess(s, d, rga_buffer_t(), sr, dr, none, -1, NULL, NULL, IM_SYNC);
    if (!Ok(st))
    {
      err_ = std::string("improcess: ") + StatusText(st);
      return false;
    }
    return true;
  }

  bool crop_to_origin(const plat::RgaImage &src, const plat::RgaRect &srect,
                      const plat::RgaImage &dst) override
  {
    // 1:1 裁到原点：srect 的尺寸必须能整块放进 dst
    const plat::RgaRect drect(0, 0, srect.w, srect.h);
    std::string why;
    if (!Precheck("crop_to_origin", src, srect, dst, drect, why))
    {
      err_ = why;
      return false;
    }

    // imcrop 的 rect 只约束**源**，图像落到 dst 原点 —— 正好是本原语的语义
    rga_buffer_t s = wrapbuffer_fd(src.fd, src.width, src.height, RkFormat(src.fmt),
                                   src.stride, src.height);
    rga_buffer_t d = wrapbuffer_fd(dst.fd, dst.width, dst.height, RkFormat(dst.fmt),
                                   dst.stride, dst.height);
    im_rect rect = {srect.x, srect.y, srect.w, srect.h};

    const IM_STATUS st = imcrop(s, d, rect);
    if (!Ok(st))
    {
      err_ = std::string("imcrop: ") + StatusText(st);
      return false;
    }
    return true;
  }

private:
  // 参数闸门：宁可拒绝，不猜。
  //   · 图像描述（fd/宽高/步长/格式）能不能用；
  //   · 两个矩形必须整块落在各自的图里（RGA 不会帮你裁目标，越界会写到别人的内存
  //     上，比 CPU 路径危险得多 → 一律交给调用方回退 CPU）；
  //   · YUV 4:2:0 的偶数约束。
  // ★ 这里**只校验各自落在自己图内**，不拿 drect 跟"源尺寸"比大小（BUG_CASES §2.41）：
  //   letterbox 的画布（模型输入 640×640）比源（1024×576）高是正常用法；历史上拿
  //   画布高去比源高，导致"任何源高 < 模型输入边长"的通路每帧全失败。
  bool Precheck(const char *op, const plat::RgaImage &src, const plat::RgaRect &srect,
                const plat::RgaImage &dst, const plat::RgaRect &drect, std::string &why)
  {
    if (!ready_)
    {
      why = std::string(op) + ": RGA 不可用（" + backend_ + "）";
      return false;
    }
    if (!src.valid() || !dst.valid())
    {
      char buf[220];
      std::snprintf(buf, sizeof(buf),
                    "%s: 图像描述非法（fd %d→%d，src %dx%d stride %d，dst %dx%d stride %d）",
                    op, src.fd, dst.fd, src.width, src.height, src.stride, dst.width,
                    dst.height, dst.stride);
      why = buf;
      return false;
    }
    if (RkFormat(src.fmt) < 0 || RkFormat(dst.fmt) < 0)
    {
      why = std::string(op) + ": 本后端不支持的像素格式（src fmt=" +
            std::to_string(static_cast<int>(src.fmt)) + "，dst fmt=" +
            std::to_string(static_cast<int>(dst.fmt)) + "）";
      return false;
    }
    if (srect.empty() || drect.empty() || srect.x < 0 || srect.y < 0 || drect.x < 0 ||
        drect.y < 0 || srect.x + srect.w > src.width || srect.y + srect.h > src.height ||
        drect.x + drect.w > dst.width || drect.y + drect.h > dst.height)
    {
      char buf[260];
      std::snprintf(buf, sizeof(buf),
                    "%s: 参数越界（src(%d,%d %dx%d) 取自 %dx%d，dst(%d,%d %dx%d) 放进 %dx%d）",
                    op, srect.x, srect.y, srect.w, srect.h, src.width, src.height, drect.x,
                    drect.y, drect.w, drect.h, dst.width, dst.height);
      why = buf;
      return false;
    }
    if (Is420(src.fmt) &&
        (((src.width | src.height | srect.x | srect.y | srect.w | srect.h) & 1) != 0))
    {
      char buf[200];
      std::snprintf(buf, sizeof(buf),
                    "%s: NV12/YUV420P 的宽高与偏移必须为偶数（src %dx%d，rect(%d,%d %dx%d)）",
                    op, src.width, src.height, srect.x, srect.y, srect.w, srect.h);
      why = buf;
      return false;
    }
    if (Is420(dst.fmt) &&
        (((dst.width | dst.height | drect.x | drect.y | drect.w | drect.h) & 1) != 0))
    {
      char buf[200];
      std::snprintf(buf, sizeof(buf),
                    "%s: NV12/YUV420P 的宽高与偏移必须为偶数（dst %dx%d，rect(%d,%d %dx%d)）",
                    op, dst.width, dst.height, drect.x, drect.y, drect.w, drect.h);
      why = buf;
      return false;
    }
    // 4:2:2（YUYV）：只有水平方向 2:1 下采样，所以只查宽度与水平偏移（高度不查）。
    if ((Is422Packed(src.fmt) && (((src.width | srect.x | srect.w) & 1) != 0)) ||
        (Is422Packed(dst.fmt) && (((dst.width | drect.x | drect.w) & 1) != 0)))
    {
      char buf[240];
      std::snprintf(buf, sizeof(buf),
                    "%s: YUYV422 的宽度与水平偏移必须为偶数（src %dx%d (%d,%d %dx%d)，"
                    "dst %dx%d (%d,%d %dx%d)）",
                    op, src.width, src.height, srect.x, srect.y, srect.w, srect.h,
                    dst.width, dst.height, drect.x, drect.y, drect.w, drect.h);
      why = buf;
      return false;
    }
    return true;
  }

  bool ready_;
  const char *backend_;
  std::string err_;
};

} // namespace

// 工厂符号由 CMake 选中的那份 TU 提供（本文件 = Rockchip 后端）
plat::RgaInterface *plat::CreateRga() { return new RockchipRga(); }
