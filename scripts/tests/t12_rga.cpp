// T12：platform/rga 适配层的**像素级**验收（探针，由 run_t12_rga.sh 触发）
//
// 为什么要有它：RGA 从两个节点里的私有 pimpl 收敛成 platform 层的一个子库
//   （src/platform/rga/，接口 src/platform/include/rga_interface.h）之后，
//   "接口换个形状还能不能出正确像素" 必须能一条命令验回来 —— 只看节点日志
//   （`rga_fail=0`）证明不了「落位对不对、有没有写坏别人的内存」。
//
// 覆盖：
//   ① 自检       ready() / backend()（编译期后端 + 运行期头库版本）
//   ② 快路径     crop_to_origin：640x360 NV12 裁 (64,64,128,64) → 128x64，逐像素比对
//   ③ 通用原语   blit：NV12→NV12 带目标偏移（PiP 第二段），框外像素不许被写
//   ④ 色转缩放   blit：NV12→RGB888 整幅缩到 320x180，灰度值必须与 Y 对得上
//                 （★ RgaImage::stride 是**像素**；3 字节格式的 FrameBuffer stride 是
//                  字节，探针里要先除 3 —— 不换算会得到 `RGA_BLIT fail: Invalid argument`，
//                  即 DESIGN_AI §8 坑 9；本探针第一次跑就是这么挂的）
//   ⑤ 参数闸门   越界矩形必须返回 false 且 last_error 带「参数越界」（RGA 不帮裁目标，
//                 越界会写到别人的内存上，必须拒）
//
// 返回码：0 = 全过；1 = 本平台没有硬件 2D（脚本按 SKIP 处理）；2 = 内存分配失败；3 = 断言失败
#include "frame_buffer.h"
#include "rga_interface.h"

#include <cstdio>
#include <cstring>

namespace {

void FillYuv(FrameBuffer &fb, int y, int uv)
{
  for (int r = 0; r < fb.height; ++r)
    std::memset(fb.data[0] + static_cast<size_t>(r) * fb.stride[0], y, fb.width);
  for (int r = 0; r < fb.height / 2; ++r)
    std::memset(fb.data[1] + static_cast<size_t>(r) * fb.stride[1], uv, fb.width);
}

plat::RgaImage ImageOf(const FrameBuffer &fb, plat::RgaFormat f)
{
  // ★ FrameBuffer::stride[0] 对 NV12/YUV420P 是**像素**，对 3 字节格式是**字节**（见
  //   frame_buffer.h 的 CalcMemoryLayout）；RgaImage::stride 一律是像素，所以要换算。
  const int stride = (f == plat::RgaFormat::RGB888 || f == plat::RgaFormat::BGR888)
                         ? fb.stride[0] / 3
                         : fb.stride[0];
  return plat::RgaImage(fb.fd(), fb.width, fb.height, stride, f);
}

int g_fail = 0;

void Check(bool ok, const char *what)
{
  std::printf("[%s] %s\n", ok ? "PASS" : "FAIL", what);
  if (!ok)
    ++g_fail;
}

} // namespace

int main()
{
  plat::RgaInterface *rga = plat::CreateRga();
  std::printf("[probe] backend=%s ready=%d err=%s\n", rga->backend(),
              static_cast<int>(rga->ready()), rga->last_error().c_str());
  if (!rga->ready())
  {
    // 非 rk3588 或 BUILD_RGA=OFF：本探针没有可验的东西（脚本按 SKIP 计）
    std::printf("[SKIP] 没有可用的硬件 2D 后端（%s）\n", rga->backend());
    delete rga;
    return 1;
  }
  Check(true, "ready() == true（编译期有后端 + 运行期头库版本一致）");

  FrameBuffer src, mid, dst, rgb;
  const bool alloc_ok = src.Allocate(640, 360, PixelFormat::FMT_NV12, 16) &&
                        mid.Allocate(128, 64, PixelFormat::FMT_NV12, 16) &&
                        dst.Allocate(640, 360, PixelFormat::FMT_NV12, 16) &&
                        rgb.Allocate(320, 180, PixelFormat::FMT_BGR888, 16);
  Check(alloc_ok && src.fd() >= 0 && mid.fd() >= 0 && dst.fd() >= 0 && rgb.fd() >= 0,
        "四块 dma-buf 分配成功（帧内存池；没有 fd 就验不了硬件路径）");
  if (!alloc_ok || src.fd() < 0)
  {
    delete rga;
    return 2;
  }

  FillYuv(src, 100, 128); // 源画面：Y=100 的均匀灰
  FillYuv(mid, 0, 128);   // 中转块先填 0（有像素落进来才看得见）
  FillYuv(dst, 0, 128);   // 目标块同样先填 0

  // ---- ② crop_to_origin：源 (64,64) 起的 128x64 → 中转块原点 ----
  const bool ok_crop =
      rga->crop_to_origin(ImageOf(src, plat::RgaFormat::NV12), plat::RgaRect(64, 64, 128, 64),
                          ImageOf(mid, plat::RgaFormat::NV12));
  Check(ok_crop, "crop_to_origin 返回 true");
  int mid_hit = 0;
  for (int r = 0; r < mid.height; ++r)
    for (int c = 0; c < mid.width; ++c)
      if (mid.data[0][static_cast<size_t>(r) * mid.stride[0] + c] == 100)
        ++mid_hit;
  std::printf("[probe] 中转块命中像素: %d/%d（应全中）\n", mid_hit, mid.width * mid.height);
  Check(mid_hit == mid.width * mid.height, "中转块整块 = 源像素（imcrop 像素一致）");

  // ---- ③ blit NV12→NV12：中转块原点 → 目标 (256,192) ----
  const bool ok_paste = rga->blit(ImageOf(mid, plat::RgaFormat::NV12),
                                  plat::RgaRect(0, 0, 128, 64),
                                  ImageOf(dst, plat::RgaFormat::NV12),
                                  plat::RgaRect(256, 192, 128, 64));
  Check(ok_paste, "blit（NV12→NV12，带目标偏移）返回 true");
  const uint8_t inside = dst.data[0][192 * dst.stride[0] + 256];
  const uint8_t outside = dst.data[0][0];
  std::printf("[probe] dst(256,192)=%d dst(0,0)=%d（应 100 / 0）\n", inside, outside);
  Check(inside == 100 && outside == 0, "目标框内被写上、框外未被写（没错位/没溢出）");

  // ---- ④ blit NV12→RGB888：整幅 640x360 → 320x180 ----
  const bool ok_rgb = rga->blit(ImageOf(src, plat::RgaFormat::NV12),
                                plat::RgaRect(0, 0, 640, 360),
                                ImageOf(rgb, plat::RgaFormat::RGB888),
                                plat::RgaRect(0, 0, 320, 180));
  Check(ok_rgb, "blit（NV12→RGB888，带缩放）返回 true");
  const uint8_t *p = rgb.data[0] + (90 * rgb.stride[0] + 160 * 3);
  std::printf("[probe] rgb 中心像素 = (%d,%d,%d)（Y=100 应 ≈ 97~101 且三通道相等）\n", p[0],
              p[1], p[2]);
  Check(p[0] > 85 && p[0] < 115 && p[0] == p[1] && p[1] == p[2],
        "NV12→RGB888 灰度值与 Y 一致（色转生效）");

  // ---- ④b NV12→BGR888（只换格式）：信息性，不判定 ----
  const bool ok_bgr = rga->blit(ImageOf(src, plat::RgaFormat::NV12),
                                plat::RgaRect(0, 0, 640, 360),
                                ImageOf(rgb, plat::RgaFormat::BGR888),
                                plat::RgaRect(0, 0, 320, 180));
  std::printf("[probe-info] NV12→BGR888 返回=%d err=%s\n", static_cast<int>(ok_bgr),
              rga->last_error().c_str());

  // ---- ⑤ 越界必须被拒 ----
  const bool bad = rga->blit(ImageOf(src, plat::RgaFormat::NV12),
                             plat::RgaRect(0, 0, 640, 360),
                             ImageOf(mid, plat::RgaFormat::NV12),
                             plat::RgaRect(64, 32, 128, 64));
  std::printf("[probe] 越界返回=%d err=%s\n", static_cast<int>(bad), rga->last_error().c_str());
  Check(!bad && rga->last_error().find("参数越界") != std::string::npos,
        "越界矩形被拒且 last_error 说明原因");

  src.Release();
  mid.Release();
  dst.Release();
  rgb.Release();
  delete rga;

  std::printf("==== T12 RGA: %s（fail=%d）====\n", g_fail == 0 ? "ALL PASS" : "FAIL", g_fail);
  return g_fail == 0 ? 0 : 3;
}
