#ifndef AI_PREPROCESS_H
#define AI_PREPROCESS_H

// ============================================================
// AiPreprocess —— AI 输入预处理：NV12(dma-buf) → RGB888(dma-buf)
//
// 为什么需要这一层：im2d 的头（rockchip/im2d.h）只允许出现在 rk3588 的编译
// 单元里，头文件不能泄漏；手法与 module_osd/osd_rga.h 完全一致（pimpl）。
//
// 为什么用 RGA 而不是 CPU：1080p NV12→RGB888 双线性在 A76 上约 8–15 ms，
// RGA 实测 1.73 ms（DESIGN_AI §5.1 rga_bench）。而且 RGA 直写 rknn 的
// dma-buf 已在 P0 验通（TESTLOG §5.65），两段内存都是 fd，零拷贝。
//
// ⚠️ 本层**不做 int8 偏移**：模型的输入是 int8 zp=-128，而 RGA 只能出
//   uint8(0..255)，两者差 128。P0 实测 `imquantize()` 在 RK3588 上直接
//   status=0（走 RGA2 的 blit 路径，芯片只有 RGA3），`improcess()+nn` 返回
//   成功但**静默忽略 offset**（DESIGN_AI §8 坑 6）。所以偏移只能由
//   rknn_inputs_set(UINT8) 承担（0.332 ms/次，P2 采用）。
//
// 线程模型：一个实例只在 AiNode::run()（或 P2 的推理线程）里用，不做跨线程
//   保护 —— im2d 内部有锁，而节点本来就是单线程调用。
//
// 阶段：P1 = 只做后端自检（编译期 EVS_ENABLE_RGA + 运行期 imcheckHeader）
//   并把 backend() 打进启动日志；转换函数 P2 才被调用。
// ============================================================

#include <string>

class AiPreprocess {
public:
  AiPreprocess();
  ~AiPreprocess();

  // 编译期（EVS_ENABLE_RGA）+ 运行期（imcheckHeader 头/库版本自检）都过才 true。
  // false 时调用方**不要**每帧重试（重试只会刷日志），按 CPU/放弃处理。
  bool ready() const;

  // 后端描述："rga" / "cpu(no-rga)" / "cpu(version-mismatch)"（日志与验收用）
  const char *backend() const;

  // 最近一次失败原因（形如 "improcess: IM_STATUS_NOT_SUPPORTED（…）"），成功不清空
  const std::string &last_error() const;

  // NV12 的 fd → RGB888 的 fd：硬件缩放 + 色转，同步（IM_SYNC）返回。
  //   src_stride   是**像素**步长（NV12 的字节步长 == 像素步长）；
  //   dst_stride   也是**像素**步长 —— ★ RGA 驱动会把 RGB888 的 wstride 当像素数
  //     再乘 3 算字节数；这里若按字节（640*3=1920）传，驱动会以为一行 1920 像素，
  //     要求 1920*640*3 = 3.6 MB 的 dma-buf，而实际只有 1.2 MB → `RGA_BLIT fail:
  //     Invalid argument`（实测，见 TESTLOG §5.67）。
  //   dst_w/dst_h  是整块目标缓冲的逻辑尺寸；
  //   dst_rect     是**实际落笔区域**（letterbox 时只写中间一块，边条由调用方预填）。
  //   NV12 的硬约束：宽高偶数、stride ≥ 宽；不满足直接返回 false（不猜）。
  //   返回 false 时 last_error() 给出 IM_STATUS 名字，调用方按"本帧不推理"处理。
  bool nv12_to_rgb888(int src_fd, int src_w, int src_h, int src_stride, int dst_fd,
                      int dst_w, int dst_h, int dst_stride, int dst_x, int dst_y,
                      int dst_rect_w, int dst_rect_h);

private:
  AiPreprocess(const AiPreprocess &);
  AiPreprocess &operator=(const AiPreprocess &);

  struct Impl;
  Impl *impl_;
};

#endif // AI_PREPROCESS_H
