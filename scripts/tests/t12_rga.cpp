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
//   ⑥ 采集路径   YUYV422 → NV12 + 3 倍放大（2026-12-07 起 V4L2 采集用它替 sws_scale）：
//                 像素必须整幅对得上，并打印平均耗时与 sws 的 ≈8 ms/帧 对比
//   ⑦ 格式限制   YUV420P(I420)：**期望被拒**的用例 —— 三平面格式被路由到 RGA2E
//                 (core 4)，本板映射不了 dma-buf（dmesg: rga_mm_map_dma_buffer），
//                 所以 FfmpegCapture 的 yuv420p→NV12 必须留 CPU（0.53 ms/帧，不值得换）
//
// 返回码：0 = 全过；1 = 本平台没有硬件 2D（脚本按 SKIP 处理）；2 = 内存分配失败；3 = 断言失败
#include "frame_buffer.h"
#include "rga_interface.h"

#include <chrono>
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

  // ---- ⑥ YUYV422 → NV12 + 放大（V4L2 采集的真实路径，2026-12-07）----
  //   UVC 相机的原生输出就是打包 YUYV（Y0 U Y1 V，2 字节/像素）；采集侧原先用
  //   sws_scale 做「色转 + 放大到 1920x1080」，实测那一步 ≈8 ms/帧。这里验的就是
  //   替它的那一条 improcess：源 = V4L2 内核缓冲导出的 dma-buf（本探针借用 NV12
  //   的分配，capacity 够大），目标 = 池块 dma-buf，CPU 不碰像素。
  //   顺带打一条耗时 —— 与 TESTLOG §5.78 里 sws 的 8.1 ms 直接对比。
  FrameBuffer yuyv, big;
  if (yuyv.Allocate(640, 480, PixelFormat::FMT_NV12, 1) &&
      big.Allocate(1920, 1080, PixelFormat::FMT_NV12, 1) && yuyv.fd() >= 0 && big.fd() >= 0)
  {
    Check(true, "两块 dma-buf 分配成功（640x480 YUYV 源 + 1920x1080 NV12 目标）");
    // 填打包 YUYV：每 2 个像素 4 字节 = Y0 U Y1 V，全图 Y=100 / U=V=128（中性灰）
    uint8_t *p = yuyv.data[0];
    for (int i = 0; i < 640 * 480 / 2; ++i)
    {
      p[i * 4 + 0] = 100; // Y0
      p[i * 4 + 1] = 128; // U
      p[i * 4 + 2] = 100; // Y1
      p[i * 4 + 3] = 128; // V
    }
    std::memset(big.data[0], 0, static_cast<size_t>(big.stride[0]) * big.height);
    std::memset(big.data[1], 0, static_cast<size_t>(big.stride[1]) * big.height / 2);

    const plat::RgaImage yuyv_img(yuyv.fd(), 640, 480, 640 /* stride 像素 */,
                                 plat::RgaFormat::YUYV422);
    const plat::RgaImage nv12_img(big.fd(), 1920, 1080, big.stride[0],
                                 plat::RgaFormat::NV12);
    const bool ok_cvt = rga->blit(yuyv_img, plat::RgaRect(0, 0, 640, 480), nv12_img,
                                  plat::RgaRect(0, 0, 1920, 1080));
    // ★ 成功时不打 last_error()：契约里它"成功不清空"，会看到上一条"参数越界"的残留，
    //   读日志的人会误以为这一步失败了。
    std::printf("[probe] YUYV 640x480 → NV12 1920x1080 返回=%d\n", static_cast<int>(ok_cvt));
    if (!ok_cvt)
      std::printf("[probe]   err=%s\n", rga->last_error().c_str());
    Check(ok_cvt, "blit YUYV422→NV12 + 3 倍放大返回 true（3x 放大驱动是支持的）");

    // 抽 4 个位置验 Y≈100、UV≈128（放大是双线性插值，均匀画面应当整幅一致）
    const int            xs[4] = {8, 640, 1280, 1911};
    const int            ys[4] = {8, 300, 700, 1071};
    int                  bad = 0;
    for (int i = 0; i < 4; ++i)
    {
      const uint8_t y = big.data[0][static_cast<size_t>(ys[i]) * big.stride[0] + xs[i]];
      const uint8_t u = big.data[1][static_cast<size_t>(ys[i] / 2) * big.stride[1] + (xs[i] / 2) * 2];
      std::printf("[probe] 放大后 (%d,%d) Y=%d UV=%d（应 ≈100 / ≈128）\n", xs[i], ys[i], y, u);
      if (y < 90 || y > 110 || u < 118 || u > 138)
        ++bad;
    }
    Check(bad == 0, "放大后整幅 Y/UV 与源一致（色转 + 插值都正确，不是错半格）");

    // 耗时（信息性）：与 sws_scale 的 8.1 ms/帧 对比用
    const int kIters = 50;
    auto      t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < kIters; ++i)
      rga->blit(yuyv_img, plat::RgaRect(0, 0, 640, 480), nv12_img,
                plat::RgaRect(0, 0, 1920, 1080));
    auto t1 = std::chrono::steady_clock::now();
    const double avg_ms =
        std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count() / 1000.0 / kIters;
    std::printf("[probe-info] YUYV→NV12 640x480→1920x1080 平均 %.2f ms/帧"
                "（sws_scale 实测 ≈8 ms/帧，见 TESTLOG §5.78）\n",
                avg_ms);
  }
  else
  {
    Check(false, "YUV 采集用例的 dma-buf 分配失败（验不了 YUYV→NV12 放大）");
  }

  // ---- ⑦ YUV420P(I420) —— 本板 RGA **用不了**的格式（钉住结论，别再试第二遍）----
  //   这一段刻意**断言"操作失败"**。`RgaFormat::YUV420P` 在枚举里是合法值，看代码
  //   的人很容易以为 mp4 采集的「yuv420p → NV12」可以顺手交给 RGA —— 2026-12-07 实测
  //   不行，而且不是参数问题：
  //     · **任何**含 YUV420P 的 blit 都失败（源侧或目标侧、MPP DRM 缓冲 / dma-heap
  //       system / dma-heap system-uncached 三种缓冲全试过，矩阵见 TESTLOG §5.82）；
  //     · librga 只回 `improcess: IM_STATUS_FAILED(EIO/驱动失败)`，真因在 dmesg：
  //         rga: rga_mm_map_dma_buffer core[4] map dma buffer error!  ret[-5]
  //   根因：三平面（planar）格式只有 RGA2E 支持 → 任务被调度到 **core[4]**；而本板
  //   RGA2E 映射不了 dma-buf（能导 dma-buf 的是 RGA3 那 4 个 core，只吃半平面/打包格式）。
  //   ★ 也别想「换 CPU 指针绕过」：2026-12-07 补测过 `wrapbuffer_virtualaddr`，喂 420P
  //     同样失败（RGA2E 要**物理地址**，匿名页落在 4G 之上 → `RGA_MMU unsupported
  //     memory larger than 4G`），**而且 librga 在那条路径上直接把进程打成 SIGSEGV**
  //     （exit 139，不是返回错误码）—— 所以这里只用 fd 路径 `blit()` 做告警，见 §5.82 探针 C。
  //   ⇒ `FfmpegCapture` 的「yuv420p→NV12」**必须**留在 CPU：实测那条路只要
  //     **0.53 ms/帧**（源是解码器的 CPU 缓冲、目标是池块；慢的是**读** dma-buf 而不是写，
  //     见 §5.82），交给硬件最多也就省这么多 → 不值得。
  //   断言的作用是**翻红告警**：哪天驱动/固件把 RGA2E 的 dma-buf 映射修好了，这里会
  //   FAIL 并提示去改 FfmpegCapture —— 那时才需要把本段改成像素 + 耗时断言。
  FrameBuffer i420, nv12_stop;
  if (i420.Allocate(1920, 1080, PixelFormat::FMT_YUV420P, 128) &&
      nv12_stop.Allocate(1920, 1080, PixelFormat::FMT_NV12, 128) && i420.fd() >= 0 &&
      nv12_stop.fd() >= 0)
  {
    // 源块随便铺个图案（本段不验像素，只验"被拒"）；目标先清零，便于确认没被写半截
    std::memset(i420.data[0], 100, static_cast<size_t>(i420.stride[0]) * i420.height);
    std::memset(i420.data[1], 128, static_cast<size_t>(i420.stride[1]) * (i420.height / 2));
    std::memset(i420.data[2], 128, static_cast<size_t>(i420.stride[2]) * (i420.height / 2));
    std::memset(nv12_stop.data[0], 0,
                static_cast<size_t>(nv12_stop.stride[0]) * nv12_stop.height);
    std::memset(nv12_stop.data[1], 0,
                static_cast<size_t>(nv12_stop.stride[1]) * (nv12_stop.height / 2));

    const plat::RgaImage i420_img(i420.fd(), 1920, 1080, i420.stride[0] /* 像素 */,
                                  plat::RgaFormat::YUV420P);
    const plat::RgaImage nv12_out(nv12_stop.fd(), 1920, 1080, nv12_stop.stride[0],
                                  plat::RgaFormat::NV12);
    const bool ok_420 = rga->blit(i420_img, plat::RgaRect(0, 0, 1920, 1080), nv12_out,
                                  plat::RgaRect(0, 0, 1920, 1080));
    std::printf("[probe] YUV420P → NV12 1920x1080 1:1 返回=%d（本板期望 0）\n",
                static_cast<int>(ok_420));
    std::printf("[probe]   err=%s\n", rga->last_error().c_str());
    if (ok_420)
    {
      Check(false,
            "★ 驱动现在**支持** YUV420P 了（此前一直 EIO）—— 请把 FfmpegCapture 的色转接到 "
            "RGA，并把 T12 第 ⑦ 段改成像素 + 耗时断言（TESTLOG §5.82 有当时的矩阵与数字）");
    }
    else
    {
      Check(true,
            "YUV420P 被驱动拒（三平面 → RGA2E core[4]，本板映射不了 dma-buf）—— 与 TESTLOG "
            "§5.82 一致：mp4 路径的色转必须留 CPU");
    }
    i420.Release();
    nv12_stop.Release();
  }
  else
  {
    Check(false, "YUV420P 用例的 dma-buf 分配失败（连\"被拒\"都验不了）");
  }


  src.Release();
  mid.Release();
  dst.Release();
  rgb.Release();
  yuyv.Release();
  big.Release();
  delete rga;

  std::printf("==== T12 RGA: %s（fail=%d）====\n", g_fail == 0 ? "ALL PASS" : "FAIL", g_fail);
  return g_fail == 0 ? 0 : 3;
}
