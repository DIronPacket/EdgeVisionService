#ifndef AI_ENGINE_H
#define AI_ENGINE_H

// ============================================================
// AiEngine —— 进程级单例：rknn_context + 推理线程 + 每路结果槽
//
// 为什么是单例：`rknn_run` 非线程安全，而且一个 context 就要占一份 NPU 内存；
// 4 路各建一个 context = NPU 内存 ×4、还要自己排队（DESIGN_AI §4.1）。
// 所以全进程只有 1 个 context + 1 个推理线程，各通道共享它、只按通道号区分结果。
//
// 为什么要 pimpl：`rknn_api.h` 全工程只能出现在 ai_engine.cpp 这一个编译单元里
// （与 platform/rga 的 rockchip_rga.cpp 关住 im2d 是同一个理由）。本头文件**不出现任何 rknn_* 类型**。
//
// 阶段（DESIGN_AI §7）：
//   P1：init/deinit 真做（装载模型 + 查 SDK 版本）；submit() 恒 false。
//   P2（现在）：init 额外把 9 路输出按「通道数 + H/W」配成 3 个尺度、建一块
//     NPU 输入 dma-buf（RGA 直写）并起推理线程；submit() = 投递到**深度 1
//     的覆盖式队列**（同一路旧请求直接丢弃并立即归还池块）；推理线程做
//     RGA → rknn_inputs_set(UINT8) → rknn_run → outputs_get(int8) → 解码/NMS
//     → 写 latest[ch]。
//
// 线程模型：所有 public 方法都可在任意线程调用（内部一把互斥锁）；推理线程
//   只在本类内部跑，不回调业务代码。**归还是异步的**：submit() 返回 true 表示
//   请求连同池块的所有权一起交给了本类，调用方不要再 release 那个块。
//
// 失败语义（DESIGN_AI §6.4）：init 失败**永久降级**为纯透传，不重试、不阻塞
//   视频链路；单帧失败（RGA / rknn_run / outputs_get）只丢这一帧，不影响后续。
//
// 隔离（P2 硬化，2026-12-06）：**同进程内无法捕获 rknn / librga 的段错误**
//   （SIGSEGV 属进程级，longjmp 出信号处理器是 UB），所以这里做的是"可控失败
//   的隔离"，分三层：
//     ① 帧级：worker 里 try/catch 兜底 C++ 异常（异常跨线程 = terminate）；
//        无论走哪条路，池块都由幂等的 AiFrameRef::Release() 归还。
//     ② 熔断：连续 kMaxFailStreak 帧失败（RGA/run/get/异常）→ 判定"这款模型
//        或这块硬件在本机跑不通"，关闭 AI（清 pending / latest，submit 恒 false），
//        视频链路继续透传，不再逐帧刷错误。
//     ③ 看门狗：单帧处理超过 kHangTimeoutUs 未返回（驱动卡死）→ 放弃该线程
//        （detach）并熔断；**ctx 有意不销毁** —— 卡住的线程随时可能返回，销毁就是
//        UAF。代价是进程内泄漏一份 NPU 上下文，换来媒体进程存活。
//   真崩溃（段错误/abort）由 crash_handler 抓 core + systemd 重启兜底；
//   要"AI 崩了视频一秒不断"只能拆进程（DESIGN_AI §3.5 形态 D，本期不做）。
// ============================================================

#include "ai_types.h"

#include <memory>
#include <string>

class AiEngine {
public:
  static AiEngine &instance();

  // 装载 cfg.model 并查 SDK/驱动版本。**幂等**：同进程多个 AiNode 调多次只
  // 真正 init 一次（内部引用计数），对应地 deinit() 也只减引用。
  // 返回 false 时 last_error() 说明原因（没编 RKNN / 模型不存在 / rknn_init 失败）。
  bool init(const AiConfig &cfg);

  // 引用计数 -1；归零才停推理线程 + rknn_destroy。
  // **必须先停线程再销毁 ctx**，且线程停下时把 pending 里的池块全部归还。
  void deinit();

  bool ready() const;

  // 是否已熔断（连续失败 / 卡死 → 本进程不再做推理，submit() 恒 false）。
  // 节点用它决定要不要打一条"AI 已关闭，转透传"的日志（只打一次）。
  bool degraded() const;

  // "api_version: 2.3.0 (…), drv_version: 0.9.8"（日志与验收自检用；未就绪为空）
  std::string sdk_version() const;

  std::string last_error() const;

  // 提交一帧给推理线程。返回 true = 所有权已转移（**调用方不要再 release 池块**）；
  // 返回 false = 本帧不会产出新结果，调用方按"继续透传 + 自己归还块"处理。
  // 同一通道只保留最新一个请求（覆盖式）：被覆盖的那帧立即归还并计入 dropped。
  bool submit(int channel, const AiRequest &req);

  // 该通道最近一次结果（还没出结果时为空；抽掉的帧靠它继续画框/上报）
  std::shared_ptr<const AiResult> latest(int channel) const;

private:
  AiEngine();
  ~AiEngine();
  AiEngine(const AiEngine &);
  AiEngine &operator=(const AiEngine &);

  struct Impl;

  // 推理线程主体（静态成员：线程里只碰 Impl，不碰单例的 this）
  static void WorkerMain(Impl *impl);
  // 跑一次完整推理：RGA → inputs_set → run → outputs_get → 解码 → 发布结果
  static void ProcessOne(Impl *impl, int channel, AiRequest &req);
  // 看门狗触发（由 submit 在媒体线程调用）：判推理线程卡死 → 放弃线程 + 熔断。
  //   不能 join（线程正卡着），只能 detach；ctx 因此**有意不销毁**（见文件头 ③）。
  static void TripHang(Impl *impl);

  Impl *impl_;
};

#endif // AI_ENGINE_H
