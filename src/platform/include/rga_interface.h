#ifndef PLATFORM_RGA_INTERFACE_H
#define PLATFORM_RGA_INTERFACE_H

#include <string>

// ============================================================
// 硬件 2D 加速（缩放 / 裁剪 / 格式转换 / 1:1 搬移）的平台抽象 —— `rga` 子库
//
// 为什么要有这一层（2026-12-07）：
//   硬件 2D 单元**每家芯片都不一样** —— RK3588 是 RGA3（rockchip/im2d.h +
//   librga.so），海思是 TDE / HiFB，早期瑞芯微是 RGA2。以前这些调用直接散在
//   `module_osd/osd_rga.cpp`（PiP 两段式）和 `module_ai/ai_preprocess.cpp`
//   （NV12→RGB888）两个节点里：换一家芯片要改两个节点，im2d 的头还会跟着
//   节点到处走。现在收敛成 platform 适配层的一个模块：
//     - 上层（`module_*`）只 include 本头文件，不认识 im2d / RGA / TDE 的类型；
//     - 每个平台一份实现（`rockchip_rga.cpp` / 将来 `hisi_rga.cpp` …）由
//       子库 CMake **二选一编译**，`CreateRga()` 的符号由选中的那份 TU 提供；
//     - 没有硬件 2D（或开关关掉）的平台编译 `null_rga.cpp`：`ready()` 恒 false，
//       节点照旧走自己的 CPU 回退 —— 一份节点代码，两种构建都不改。
//   分层纪律与 `capture` / `decoder` / `encoder` 完全一致（platform/README.md §3）。
//
// 线程模型：一个实例只在**一个线程**里用（im2d / TDE 内部有锁，但上游节点本来
//   就是单线程逐帧）。要跨线程用就每线程各建一个（CreateRga 很便宜）。
//
// ⚠ 本模块**不拥有内存**：只 wrap 已有的 dma-buf fd，从不分配/释放
//   （`FrameBuffer` 的块归内存池管，HANDOFF §2.4-5：谁取块谁释放）。
// ============================================================

namespace plat
{

// 像素格式：**本模块自己的枚举**。既不用 rk/hisi 的宏（换芯片就换宏），
// 也不用 common 的 PixelFormat（那里没有 RGB888，而 AI 的 NPU 输入要它）。
enum class RgaFormat
{
  UNKNOWN = 0,
  NV12,     // Y 平面 + 交织 UV（半平面 4:2:0）—— 编码器/相机最常见的输出
  YUV420P,  // 三平面 4:2:0（I420）
            // ★ RK3588 实测**不可用**（2026-12-07）：三平面格式只能跑 RGA2E(core 4)，
            //   而它在本板映射不了 dma-buf（`rga_mm_map_dma_buffer core[4] … ret[-5]`，
            //   MPP DRM / dma-heap 各种缓冲都一样）→ 一律 EIO。留着枚举是给别的平台
            //   / 将来驱动修好后用；mp4 采集的 yuv420p→NV12 只能留 CPU（0.53 ms/帧）。
            //   证据：TESTLOG §5.82 · T12 第 ⑦ 段（翻红告警）· rga/README.md §4。 
  RGB888,   // 3 字节/像素 R,G,B —— RKNN 输入 / 部分算法输入
  BGR888,   // 3 字节/像素 B,G,R —— OpenCV 系
  // 打包 4:2:2：Y0 U Y1 V（2 字节/像素，UV 水平 2:1 下采样，没有独立平面）。
  // ★ 2026-12-07 追加，只为一件事：**UVC 相机的原生输出就是 YUYV**。采集侧
  //   （`platform/capture/v4l2_source/v4l2_capture.cpp`）把「YUYV → NV12 + 缩放」
  //   整体交给硬件一次做完，替代 `sws_scale`（实测 1080p 输出那一步 ≈8 ms/帧）。
  //   放在枚举末尾（而不是塞进 YUV 组中间）是为了不动已有取值的数值。
  YUYV422
};

// 一块**已存在**的内存（dma-buf）的描述。
struct RgaImage
{
  int fd;              // dma-buf fd，必须 ≥ 0（裸指针请走调用方自己的 CPU 路径）
  int width;           // 逻辑宽（像素）
  int height;          // 逻辑高（像素）
  int stride;          // ★ **像素**步长（每行像素数，不是字节数），必须 ≥ width
  RgaFormat fmt;

  RgaImage() : fd(-1), width(0), height(0), stride(0), fmt(RgaFormat::UNKNOWN) {}
  RgaImage(int fd_, int w, int h, int stride_, RgaFormat f)
      : fd(fd_), width(w), height(h), stride(stride_), fmt(f) {}

  // 只检查"能不能当硬件 2D 的输入/输出"，具体约束（偶数宽高、越界）由实现判
  bool valid() const
  {
    return fd >= 0 && width > 0 && height > 0 && stride >= width &&
           fmt != RgaFormat::UNKNOWN;
  }
};

// 像素矩形（左闭右开，坐标相对所在帧左上角；与 pre::Rect 同语义）
struct RgaRect
{
  int x, y, w, h;

  RgaRect() : x(0), y(0), w(0), h(0) {}
  RgaRect(int x_, int y_, int w_, int h_) : x(x_), y(y_), w(w_), h(h_) {}

  bool empty() const { return w <= 0 || h <= 0; }
};

// ============================================================
// 抽象接口：**只有两个原语**，够覆盖本工程所有 2D 硬件需求
//   · blit()           —— src 的 srect → dst 的 drect（可缩放 + 可转格式 + 可带偏移）
//   · crop_to_origin() —— 1:1 裁到目标原点（PiP 第一段的快路径，走 imcrop）
// 想用硬件做某件"两个原语拼不出来"的事之前，先想清楚是不是该加第三个原语 ——
// 每加一个原语，每个平台都要实现一遍（这才是抽象层的成本）。
// ============================================================
class RgaInterface
{
public:
  virtual ~RgaInterface() {}

  // 编译期（有没有后端）+ 运行期（头文件版本 vs .so 版本）都通过才 true。
  // false 时调用方**不要**每帧重试（只会刷日志），按 CPU/放弃处理。
  virtual bool ready() const = 0;

  // 后端描述，直接进启动日志："rga" / "cpu(no-rga)" / "cpu(version-mismatch)"
  // （这三串字符串是验收脚本与 T9/T11 断言用的，不要改写）
  virtual const char *backend() const = 0;

  // 最近一次失败原因（形如 \"improcess: IM_STATUS_NOT_SUPPORTED（…）\"），成功不清空
  virtual const std::string &last_error() const = 0;

  // 通用原语：把 src 的 srect 落到 dst 的 drect。
  //   drect.w/h 与 srect.w/h 不同 → 缩放；双方格式不同 → 色转；
  //   都相同 → 1:1 搬移（带目标偏移，imcrop 表达不了，PiP 第二段用它）。
  //   同步返回（IM_SYNC / TDE 同步提交）：返回 true 时像素已经写完。
  //   ⚠ 硬件**不帮**你填 letterbox 边条（DESIGN_AI §8 坑 4），边条由调用方预填。
  virtual bool blit(const RgaImage &src, const RgaRect &srect, const RgaImage &dst,
                    const RgaRect &drect) = 0;

  // 快路径：把 src 的 srect 原样裁到 dst 的原点 (0,0)。
  //   尺寸不变、不做缩放；目标需要偏移时用 blit()（srect 与 drect 各自独立）。
  virtual bool crop_to_origin(const RgaImage &src, const RgaRect &srect,
                              const RgaImage &dst) = 0;

protected:
  RgaInterface() {}
  RgaInterface(const RgaInterface &);
  RgaInterface &operator=(const RgaInterface &);
};

// 工厂：按平台返回实现（CMake 二选一编译，见 rga/CMakeLists.txt）。
// 返回的指针由调用方 delete（一般挂在节点对象里）。**不会返回 NULL。**
RgaInterface *CreateRga();

} // namespace plat

#endif // PLATFORM_RGA_INTERFACE_H
