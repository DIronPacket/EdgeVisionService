#ifndef OSD_RGA_H
#define OSD_RGA_H

// ============================================================
// OsdRga —— PiP 的 RGA 1:1 搬移封装（S5）
//
// 为什么需要这一层：im2d 的头文件（rockchip/im2d.h）只允许出现在 rk3588 的
// 编译单元里（与 MPP 同一个理由，见 frame_mem.h 的说明）。这里用 pimpl 把
// im2d 类型关在 osd_rga.cpp 内，module_osd.h 不 include 任何 RGA 头。
//
// 板端实测（2026-12-02，S5 探针 TESTLOG §5.39，DRM 池块 + wrapbuffer_fd）：
//
//   | 调用 | 语义 | 结果 |
//   | --- | --- | --- |
//   | imcrop(src, dst, rect) | **rect 只是源裁剪框**，图像落到 dst 的 (0,0) | 成功，像素一致 |
//   | improcess(src, dst, {}, srect, drect, {}, …) | 源框与目标框**各自独立** | 成功，像素一致（640×360 与 1080p 480×270 都验过）|
//   | imfill / imblend→NV12 / imcvtcolor NV12↔RGBA | 填充 / 混合 / 跨格式 | 全部 EIO（S0 结论不变）|
//
// ★ 关键纠正：设计稿曾写「imcrop 的 rect 同时是源裁剪框与落位」，实测**不是** ——
//   rect 只约束源；落位永远是 dst 原点。所以两段式的分工固定成：
//     第一段 crop_to_origin()：imcrop(frame → pip_buf, rect=src_rect)   // 裁到中转缓冲原点
//     第二段 paste_from_origin()：improcess(pip_buf → frame, srect=原点, drect=目标框)
//   不这么拆的话，源偏移与目标偏移无法同时表达（PiP 恰好两者不同），
//   而且「先拷到中转」顺带解决源/目标在同一帧里重叠时的自我覆盖。
//
// 线程模型：一个实例只在 OsdNode::run() 线程里用（与 draw_pip 同线程）。
//   im2d 内部有锁，但这里不做跨线程保护 —— 节点本来就是单线程逐帧。
// ============================================================

#include <string>

class OsdRga
{
public:
  OsdRga();
  ~OsdRga();

  // 编译期（EVS_ENABLE_RGA）+ 运行期（imcheckHeader 头/库版本自检）都通过才为 true。
  // 为 false 时调用方直接走 CPU 路径，不要反复重试（重试只会刷日志）。
  bool ready() const;

  // 后端描述："rga" / "cpu(no-rga)" / "cpu(version-mismatch)"（日志与 T9 断言用）
  const char *backend() const;

  // 第一段：把 src 帧内 (src_x, src_y, w, h) 裁到 dst 帧的原点 (0,0)。
  //   src_stride / dst_stride 是 Y 平面步长（像素），NV12 要求 stride ≥ 宽且为偶数。
  //   返回 false 时 last_error() 给出 IM_STATUS 名字，调用方负责回退 CPU。
  bool crop_to_origin(int src_fd, int src_w, int src_h, int src_stride, int src_x, int src_y,
                      int w, int h, int dst_fd, int dst_w, int dst_h, int dst_stride);

  // 第二段：把 src 帧的原点 (0,0,w,h) 贴到 dst 帧的 (dst_x, dst_y)。
  //   走 improcess（独立 srect / drect）—— imcrop 表达不了目标偏移。
  bool paste_from_origin(int src_fd, int src_w, int src_h, int src_stride, int w, int h,
                         int dst_fd, int dst_w, int dst_h, int dst_stride, int dst_x, int dst_y);

  // 最近一次失败的原因（形如 "imcrop: IM_STATUS_NOT_SUPPORTED（…）"），成功不清空
  const std::string &last_error() const;

private:
  struct Impl;
  Impl *impl_;
};

#endif // OSD_RGA_H
