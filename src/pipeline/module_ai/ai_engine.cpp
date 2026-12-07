#include "ai_engine.h"

#include "ai_postprocess.h" // 解码 + NMS（纯 C++14，不碰硬件）
#include "rga_interface.h"  // 预处理：平台层硬件 2D（NV12 dma-buf → RGB888 dma-buf）

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib> // getenv（EVS_AI_FAULT 测试钩子）
#include <cstring> // memset（rknn_sdk_version / letterbox 边条）
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include <sys/resource.h> // setpriority（R3：AI 线程让出 CPU 给解码）

// ★ 全工程**唯一** include rknn 头的编译单元（DESIGN_AI §4.3）。
//   其他任何 .cpp 想用 RKNN 都只能经 AiEngine 的这几个方法。
#ifdef EVS_ENABLE_RKNN
#include "rknn_api.h"
#endif

namespace {

// ============================================================
// 小工具
// ============================================================
uint64_t NowUs() {
  return static_cast<uint64_t>(
      std::chrono::duration_cast<std::chrono::microseconds>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count());
}

// 整份读模型文件。rknn_init 要的是"模型字节 + 长度"，不能传路径。
// 失败返回 false（文件不存在 / 空 / 读不满）。
bool ReadWholeFile(const std::string &path, std::vector<char> &out) {
  out.clear();
  if (path.empty())
    return false;
  std::ifstream ifs(path.c_str(), std::ios::in | std::ios::binary);
  if (!ifs.is_open())
    return false;
  ifs.seekg(0, std::ios::end);
  const std::streamoff size = ifs.tellg();
  if (size <= 0)
    return false;
  ifs.seekg(0, std::ios::beg);
  out.resize(static_cast<size_t>(size));
  ifs.read(&out[0], size);
  if (!ifs)
    return false;
  return true;
}

// letterbox 的边条填充值：YOLO 训练时的标准灰（114,114,114）。
//   RGA 不会帮我们填边条（DESIGN_AI §8 坑 4），所以由引擎在 init 时把整块
//   输入缓冲刷成 114；之后每帧 RGA 只覆盖中间那块，边条一直保持 114。
const int kLetterboxPadValue = 114;

// 每隔多少次推理打一行统计（8 fps 下 40 次 = 5 s；30 min 压测约 360 行）
const uint32_t kLogEvery = 40;

// ---- 隔离阈值（P2 硬化，2026-12-06；口径见 ai_engine.h 文件头）----
// 连续这么多帧"一粒成功都没有"就熔断。为什么是 50：8 fps 下约 6.7 s，足够滤掉
// 一次偶发抖动（RGA 抢不到硬件、NPU 偶发超时），又不至于让一台坏机器刷 6.7 s 错误。
const int kMaxFailStreak = 50;
// 单帧处理超过 3 s 判卡死：正常一帧 RGA 1.8 ms + 推理 16~20 ms（P99 26.8 ms），
// 连 P99 的 100 倍都回来了，说明不是"慢"而是"不回来了"（驱动 / NPU 挂死）。
const uint64_t kHangTimeoutUs = 3000000;

// 预处理落笔区域 + 反变换参数（拉伸模式与 letterbox 用同一套结构表达）
struct DstRect {
  int x, y, w, h;
  float pad_x, pad_y, scale_x, scale_y;
  DstRect() : x(0), y(0), w(0), h(0), pad_x(0), pad_y(0), scale_x(0), scale_y(0) {}
};

// 由源尺寸 + 模型输入尺寸算出"RGA 落笔矩形"和"解码反变换参数"。
//   letterbox=false：整幅拉伸，x/y 缩放比可以不同（16:9 → 1:1 会变形，但最省事）
//   letterbox=true ：保持长宽比 + 居中，边条已预填 114
DstRect ComputeDstRect(bool letterbox, int src_w, int src_h, int in_w, int in_h) {
  DstRect r;
  if (src_w <= 0 || src_h <= 0)
    return r;
  if (!letterbox) {
    r.x = 0;
    r.y = 0;
    r.w = in_w;
    r.h = in_h;
    r.scale_x = static_cast<float>(in_w) / static_cast<float>(src_w);
    r.scale_y = static_cast<float>(in_h) / static_cast<float>(src_h);
    return r;
  }

  const float sx = static_cast<float>(in_w) / static_cast<float>(src_w);
  const float sy = static_cast<float>(in_h) / static_cast<float>(src_h);
  const float s = sx < sy ? sx : sy;
  int w = static_cast<int>(static_cast<float>(src_w) * s + 0.5f);
  int h = static_cast<int>(static_cast<float>(src_h) * s + 0.5f);
  // 宽高压到偶数：RGA 对奇数宽做缩放时容易错半列（NV12/YUV 一族的老坑）
  if (w & 1)
    --w;
  if (h & 1)
    --h;
  if (w <= 0 || h <= 0 || w > in_w || h > in_h)
    return r;
  r.x = (in_w - w) / 2;
  r.y = (in_h - h) / 2;
  r.w = w;
  r.h = h;
  // 反变换用**实际落笔尺寸**算（比用 s 更准：w/h 取整后比值略有偏差）
  r.scale_x = static_cast<float>(w) / static_cast<float>(src_w);
  r.scale_y = static_cast<float>(h) / static_cast<float>(src_h);
  r.pad_x = static_cast<float>(r.x);
  r.pad_y = static_cast<float>(r.y);
  return r;
}

} // namespace

// ============================================================
// pimpl：rknn_context / 输入 dma-buf / 推理线程 / 版本串全关在这里，
// 头文件看不到任何 rknn 类型
// ============================================================
struct AiEngine::Impl {
  // ---- 生命周期 ----
  bool ready = false;
  int users = 0;   // init 引用计数（多通道共用一个 context）
  std::string sdk; // "api_version: … , drv_version: …"
  std::string err;
  mutable std::mutex mtx; // 保护本结构里所有字段（推理线程也用它等活）

  // ---- 结果槽 ----
  std::map<int, std::shared_ptr<const AiResult> > latest; // 每路最新结果
  std::map<int, uint32_t> dropped;                        // 每路累计丢帧

  // ---- 配置快照（init 时固定；热更不在本期范围，改配置要重启）----
  AiConfig cfg;
  int in_w = 0;   // 模型输入宽（来自 rknn INPUT_ATTR，不信配置文件）
  int in_h = 0;
  int num_cls = 0;            // 类别数（来自 cls 输出的通道数，COCO = 80）
  std::vector<AiGrid> grids;  // 3 个尺度（scale/zp/w/h 固定，data 每帧重填）
  std::vector<int> grid_box;  // grids[i].box 对应第几路输出
  std::vector<int> grid_cls;
  std::vector<int> grid_sum;

  // ---- 推理线程 ----
  std::thread worker;
  std::condition_variable cv;
  bool stop = false;
  std::map<int, AiRequest> pending; // 每路最多 1 个（覆盖式，深度 1）
  // 硬件 2D 后端（platform/rga 子库，按平台创建）。只在推理线程里用：
  //   一帧一次 blit，im2d / TDE 内部有锁，但不跨线程共享实例。
  std::unique_ptr<plat::RgaInterface> pre{plat::CreateRga()};

  // ---- 统计（日志与验收自检）----
  uint32_t run_cnt = 0;    // 成功推理次数
  uint32_t get_cnt = 0;    // rknn_outputs_get 次数
  uint32_t rel_cnt = 0;    // rknn_outputs_release 次数（必须与 get 相等）
  uint32_t fail_rga = 0;
  uint32_t fail_run = 0;

  // ---- 自愈 / 隔离（P2 硬化，2026-12-06）----
  bool degraded = false;      // 已熔断：submit 恒 false、不再产出结果
  int fail_streak = 0;        // 连续失败帧数（任何一次成功清零）
  uint32_t fail_get = 0;      // outputs_get 失败次数
  uint32_t fail_exc = 0;      // 推理线程捕获到的 C++ 异常次数
  bool busy = false;          // 推理线程正在处理一帧（看门狗用）
  uint64_t busy_since_us = 0; // 该帧开始处理的时刻
  bool abandoned = false;     // 看门狗放弃过卡死线程 → deinit 不许销毁 ctx
  int fault = 0;              // 测试故障注入：0=无 1=rga 2=run 3=hang（EVS_AI_FAULT）
  int fault_hang_ms = 0;      // fault==3 时卡住多少毫秒

  // 一帧失败：计数 + 连续失败判定。返回 true = 本次触发了熔断。
  // 失败种类只影响"哪个计数器 +1"，熔断判据对所有种类一视同仁
  // （对用户来说"RGA 一直失败"和"rknn_run 一直失败"没有区别：都没结果）。
  enum FailKind { kFailRga, kFailRun, kFailGet, kFailExc };
  bool OnFrameFail(FailKind kind, const char *what);
  void OnFrameOk();  // 一次成功 → 连续失败清零

#ifdef EVS_ENABLE_RKNN
  rknn_context ctx = 0;
  rknn_tensor_mem *in_mem = NULL;  // 输入 dma-buf：RGA 直写，NPU 直读
  rknn_input input;                // 复用（buf 固定指向 in_mem）
  std::vector<rknn_output> outs;   // 复用，避免每帧分配
#endif
};

// ============================================================
// 隔离的两条判定（都在 Impl 上：要碰 mtx / pending / latest）
// ============================================================
bool AiEngine::Impl::OnFrameFail(FailKind kind, const char *what) {
  // 池子锁是叶子锁（里面的 release 只入队 + 计数），拿它和引擎锁叠在一起是既有
  // 约定，submit() 的覆盖式丢弃也是这么做的。
  std::lock_guard<std::mutex> lock(mtx);

  switch (kind) {
  case kFailRga:
    ++fail_rga;
    break;
  case kFailRun:
    ++fail_run;
    break;
  case kFailGet:
    ++fail_get;
    break;
  case kFailExc:
    ++fail_exc;
    break;
  }
  if (degraded)
    return true;

  ++fail_streak;
  // 失败日志限流：前 3 次 + 每 100 次（一台坏机器不该把日志打爆）
  if (fail_streak <= 3 || (fail_streak % 100) == 0) {
    std::printf("[ai] 推理失败（%s），本帧跳过（连续 %d 次）\n", what, fail_streak);
  }
  if (fail_streak < kMaxFailStreak)
    return false;

  // ---- 熔断：不是"这一帧坏了"，而是"这条通路在本机跑不通" ----
  degraded = true;
  stop = true; // 推理线程处理完手头这一帧就退出（本函数若在 worker 里，返回后即退出）
  // pending 里的块必须还回去，否则池子会被慢慢抽干（与 stop 路径同一口径）
  for (std::map<int, AiRequest>::iterator it = pending.begin();
       it != pending.end(); ++it) {
    it->second.frame.Release();
  }
  pending.clear();
  // 清掉"最新结果"：下游（P3 画框 / 上报）自然停，不会拿一个冻结的框一直画
  latest.clear();
  std::printf("[ai] 熔断：连续 %d 帧推不出结果（最后原因：%s；累计 rga=%u run=%u "
              "get=%u exc=%u）→ 本进程关闭 AI，视频继续透传（重启进程才会重试）\n",
              fail_streak, what, fail_rga, fail_run, fail_get, fail_exc);
  std::fflush(stdout);
  cv.notify_all();
  return true;
}

void AiEngine::Impl::OnFrameOk() {
  std::lock_guard<std::mutex> lock(mtx);
  fail_streak = 0;
}

AiEngine &AiEngine::instance() {
  // C++14：函数内静态对象的初始化是线程安全的（C++11 起 magic static）
  static AiEngine inst;
  return inst;
}

AiEngine::AiEngine() : impl_(new Impl()) {}

AiEngine::~AiEngine() {
  deinit();
  delete impl_;
  impl_ = NULL;
}

bool AiEngine::init(const AiConfig &cfg) {
  std::lock_guard<std::mutex> lock(impl_->mtx);

  // 已经就绪 → 只加引用（第二个通道开 AI 时不再重复装载模型）
  if (impl_->ready) {
    ++impl_->users;
    return true;
  }

  // 每次真正 init 都从"干净状态"开始（熔断后重启进程 / 再次 init 不应带着旧计数）
  impl_->degraded = false;
  impl_->fail_streak = 0;
  impl_->fail_get = 0;
  impl_->fail_exc = 0;
  impl_->busy = false;
  impl_->busy_since_us = 0;
  impl_->abandoned = false;

  // ---- 测试钩子：故障注入（默认不设 → 完全不影响生产行为）----
  //   EVS_AI_FAULT=rga        每帧 RGA 直接失败 → 验证熔断
  //   EVS_AI_FAULT=run        每帧 rknn_run 直接失败 → 验证熔断
  //   EVS_AI_FAULT=hang:8000  每帧卡 8 s → 验证看门狗（阈值 3 s）
  // 存在的理由：熔断/看门狗是"只在坏硬件上才走"的路径，没有钩子就只能靠祈祷；
  // 有了钩子它们才是**每次改代码都能回归**的普通分支（TESTLOG §5.68）。
  impl_->fault = 0;
  impl_->fault_hang_ms = 0;
  const char *fault_env = std::getenv("EVS_AI_FAULT");
  if (fault_env && fault_env[0]) {
    if (std::strcmp(fault_env, "rga") == 0) {
      impl_->fault = 1;
    } else if (std::strcmp(fault_env, "run") == 0) {
      impl_->fault = 2;
    } else if (std::strncmp(fault_env, "hang:", 5) == 0) {
      impl_->fault = 3;
      impl_->fault_hang_ms = std::atoi(fault_env + 5);
      if (impl_->fault_hang_ms <= 0)
        impl_->fault_hang_ms = static_cast<int>(kHangTimeoutUs / 1000) * 3;
    }
    std::printf("[ai] ⚠ 故障注入生效：EVS_AI_FAULT=%s（仅测试用，正常部署不要设）\n",
                fault_env);
    std::fflush(stdout);
  }

#ifndef EVS_ENABLE_RKNN
  (void)cfg;
  impl_->err = "本构建未启用 RKNN（EVS_ENABLE_RKNN 未定义；需要 "
               "-DBUILD_AI_RKNN=ON 且平台为 rk3588）";
  return false;
#else
  // 1. 模型文件先查一遍：rknn_init 对坏路径只会给一个笼统的错误码，
  //    这里给出"路径不对 / 文件空"这种能直接行动的报错。
  std::vector<char> model;
  if (!ReadWholeFile(cfg.model, model)) {
    impl_->err = "模型文件读不到或为空: \"" + cfg.model + "\"";
    return false;
  }

  // 2. 装载（flag=0 = 普通装载，不预分配 IO 内存；IO 内存 P2 用
  //    rknn_create_mem + rknn_set_io_mem 自己管，为了给 RGA 直写 fd）
  rknn_context ctx = 0;
  int ret = rknn_init(&ctx, &model[0], static_cast<uint32_t>(model.size()), 0, NULL);
  if (ret != RKNN_SUCC) {
    char buf[160];
    std::snprintf(buf, sizeof(buf), "rknn_init failed(ret=%d) → passthrough", ret);
    impl_->err = buf;
    return false;
  }

  // 3. 头/库版本一致性自检（DESIGN_AI §8 坑 2：结构体布局差异会表现为
  //    "编译通过、运行乱参甚至段错误"，所以启动就问一次版本）
  rknn_sdk_version ver;
  memset(&ver, 0, sizeof(ver));
  ret = rknn_query(ctx, RKNN_QUERY_SDK_VERSION, &ver, sizeof(ver));
  if (ret != RKNN_SUCC) {
    char buf[160];
    std::snprintf(buf, sizeof(buf),
                  "rknn_query(SDK_VERSION) failed(ret=%d) → passthrough", ret);
    impl_->err = buf;
    rknn_destroy(ctx);
    return false;
  }

  // 4. 输入属性：尺寸以**模型**为准（配置文件写错时宁可打一条告警也不用错尺寸，
  //    否则 RGA 缩放完的尺寸和 NPU 期待的不一致 → 花屏/乱框）。
  rknn_input_output_num num;
  memset(&num, 0, sizeof(num));
  ret = rknn_query(ctx, RKNN_QUERY_IN_OUT_NUM, &num, sizeof(num));
  if (ret != RKNN_SUCC || num.n_input < 1 || num.n_output < 3) {
    char buf[160];
    std::snprintf(buf, sizeof(buf),
                  "rknn_query(IN_OUT_NUM) ret=%d n_input=%u n_output=%u → passthrough",
                  ret, num.n_input, num.n_output);
    impl_->err = buf;
    rknn_destroy(ctx);
    return false;
  }

  rknn_tensor_attr in_attr;
  memset(&in_attr, 0, sizeof(in_attr));
  in_attr.index = 0;
  ret = rknn_query(ctx, RKNN_QUERY_INPUT_ATTR, &in_attr, sizeof(in_attr));
  if (ret != RKNN_SUCC) {
    char buf[120];
    std::snprintf(buf, sizeof(buf), "rknn_query(INPUT_ATTR) ret=%d → passthrough",
                  ret);
    impl_->err = buf;
    rknn_destroy(ctx);
    return false;
  }
  int in_w = 0, in_h = 0;
  for (uint32_t d = 0; d < in_attr.n_dims; ++d) {
    if (in_attr.fmt == RKNN_TENSOR_NHWC) {
      if (d == 1) in_h = static_cast<int>(in_attr.dims[d]);
      if (d == 2) in_w = static_cast<int>(in_attr.dims[d]);
    } else {
      if (d == 2) in_h = static_cast<int>(in_attr.dims[d]);
      if (d == 3) in_w = static_cast<int>(in_attr.dims[d]);
    }
  }
  if (in_w <= 0 || in_h <= 0) {
    impl_->err = "模型输入维度解析失败（既不是 NHWC 也不是 NCHW）→ passthrough";
    rknn_destroy(ctx);
    return false;
  }

  // 5. 输出配对：按「通道数 + H/W」把 9 路配成 3 个尺度（DESIGN_AI §8 坑 8：
  //    顺序由导出工具决定，不能按序号硬编码）。box=64ch、cls=80ch、sum=1ch。
  std::vector<rknn_tensor_attr> out_attr(num.n_output);
  for (uint32_t i = 0; i < num.n_output; ++i) {
    memset(&out_attr[i], 0, sizeof(rknn_tensor_attr));
    out_attr[i].index = i;
    if (rknn_query(ctx, RKNN_QUERY_OUTPUT_ATTR, &out_attr[i],
                   sizeof(rknn_tensor_attr)) != RKNN_SUCC) {
      impl_->err = "rknn_query(OUTPUT_ATTR) 失败 → passthrough";
      rknn_destroy(ctx);
      return false;
    }
  }

  std::vector<AiGrid> grids;
  std::vector<int> idx_box, idx_cls, idx_sum;
  int num_cls = 0;
  for (uint32_t i = 0; i < num.n_output; ++i) {
    const rknn_tensor_attr &a = out_attr[i];
    if (a.n_dims != 4)
      continue;
    const int ch = static_cast<int>(a.dims[1]); // NCHW：第 2 维是通道
    const int oh = static_cast<int>(a.dims[2]);
    const int ow = static_cast<int>(a.dims[3]);
    if (oh <= 0 || ow <= 0)
      continue;
    size_t g = 0;
    for (; g < grids.size(); ++g)
      if (grids[g].box.h == oh && grids[g].box.w == ow)
        break;
    if (g == grids.size()) {
      grids.push_back(AiGrid());
      grids[g].box.h = oh;
      grids[g].box.w = ow;
      idx_box.push_back(-1);
      idx_cls.push_back(-1);
      idx_sum.push_back(-1);
    }
    if (ch == 64) {
      grids[g].box.scale = a.scale;
      grids[g].box.zp = a.zp;
      idx_box[g] = static_cast<int>(i);
    } else if (ch > 1) {
      grids[g].cls.scale = a.scale;
      grids[g].cls.zp = a.zp;
      grids[g].cls.h = oh;
      grids[g].cls.w = ow;
      idx_cls[g] = static_cast<int>(i);
      num_cls = ch;
    } else {
      grids[g].sum.scale = a.scale;
      grids[g].sum.zp = a.zp;
      grids[g].sum.h = oh;
      grids[g].sum.w = ow;
      idx_sum[g] = static_cast<int>(i);
    }
  }

  // 剔掉配不齐的尺度（缺 box/cls/sum 任一路就没法解码）
  std::vector<AiGrid> use_grids;
  std::vector<int> use_box, use_cls, use_sum;
  for (size_t g = 0; g < grids.size(); ++g) {
    if (idx_box[g] < 0 || idx_cls[g] < 0 || idx_sum[g] < 0)
      continue;
    AiGrid gr = grids[g];
    if (gr.box.w <= 0 || (in_w % gr.box.w) != 0)
      continue;
    gr.stride = in_w / gr.box.w; // 80 格 → 8；40 格 → 16；20 格 → 32
    use_grids.push_back(gr);
    use_box.push_back(idx_box[g]);
    use_cls.push_back(idx_cls[g]);
    use_sum.push_back(idx_sum[g]);
  }
  if (use_grids.empty() || num_cls <= 0) {
    impl_->err =
        "输出无法配成 YOLOv8 的 3 尺度（需要 64ch/80ch/1ch 成对）→ passthrough";
    rknn_destroy(ctx);
    return false;
  }

  // 6. 输入 dma-buf：整块刷成 114（letterbox 边条），RGA 每帧只覆盖中间那块。
  //    这块内存是 cacheable 的（rknn_api.h:85 明确警告），CPU 写完必须 sync。
  rknn_tensor_mem *in_mem =
      rknn_create_mem(ctx, static_cast<uint32_t>(in_w) * in_h * 3);
  if (!in_mem) {
    impl_->err = "rknn_create_mem(输入) 失败 → passthrough";
    rknn_destroy(ctx);
    return false;
  }
  if (in_mem->virt_addr) {
    memset(in_mem->virt_addr, kLetterboxPadValue, in_mem->size);
    rknn_mem_sync(ctx, in_mem, RKNN_MEMORY_SYNC_TO_DEVICE);
  }

  // 7. 全齐了：落状态 + 起推理线程
  impl_->ctx = ctx;
  impl_->in_mem = in_mem;
  impl_->in_w = in_w;
  impl_->in_h = in_h;
  impl_->num_cls = num_cls;
  impl_->grids = use_grids;
  impl_->grid_box = use_box;
  impl_->grid_cls = use_cls;
  impl_->grid_sum = use_sum;
  impl_->cfg = cfg;
  impl_->cfg.input.width = in_w; // 以模型为准（配置里的 32 倍数校验仍然有效）
  impl_->cfg.input.height = in_h;
  impl_->sdk = std::string("api_version: ") + ver.api_version +
               ", drv_version: " + ver.drv_version;
  impl_->outs.assign(num.n_output, rknn_output());
  for (uint32_t i = 0; i < num.n_output; ++i) {
    memset(&impl_->outs[i], 0, sizeof(rknn_output));
    impl_->outs[i].index = i;
    impl_->outs[i].want_float = 0; // int8 直读：后处理自己反量化（§5.1 优化项 2）
  }
  memset(&impl_->input, 0, sizeof(impl_->input));
  impl_->input.index = 0;
  impl_->input.buf = in_mem->virt_addr;
  impl_->input.size = static_cast<uint32_t>(in_w) * in_h * 3;
  impl_->input.type = RKNN_TENSOR_UINT8; // 0..255 → runtime 转 int8(zp=-128)
  impl_->input.fmt = RKNN_TENSOR_NHWC;
  impl_->input.pass_through = 0;         // 必须 0：让它做类型转换
  impl_->err.clear();
  impl_->stop = false;
  impl_->ready = true;
  impl_->users = 1;
  impl_->worker = std::thread(&AiEngine::WorkerMain, impl_);
  return true;
#endif
}

void AiEngine::deinit() {
  {
    std::lock_guard<std::mutex> lock(impl_->mtx);
    if (impl_->users > 0)
      --impl_->users;
    if (impl_->users > 0 || !impl_->ready)
      return;
    // 先让推理线程收工：它退出前会把 pending 里的池块全部归还（不能漏）
    impl_->stop = true;
  }
  impl_->cv.notify_all();
  if (impl_->worker.joinable())
    impl_->worker.join();

  std::lock_guard<std::mutex> lock(impl_->mtx);
#ifdef EVS_ENABLE_RKNN
  if (impl_->abandoned) {
    // ★ 看门狗放弃过卡死的推理线程：那个线程可能还停在 rknn_run 里面。
    //   此时销毁 ctx / dma-buf，等于给它埋一个 UAF（返回后继续用已释放的 ctx）。
    //   所以**有意不销毁**：进程内泄漏一份 NPU 上下文 + 输入缓冲，换来媒体进程
    //   活着退出（systemd 重启后资源自然回收）。这行日志是给运维看的"为什么会涨"。
    std::fprintf(stderr,
                 "[ai] 注意：因看门狗放弃过推理线程，本次不销毁 rknn ctx"
                 "（有意泄漏，避免 UAF；重启进程回收）\n");
    impl_->ctx = 0;
    impl_->in_mem = NULL;
  } else {
    // 顺序不能反：线程已经停了才能销毁 ctx / 输入 mem
    if (impl_->in_mem && impl_->ctx) {
      rknn_destroy_mem(impl_->ctx, impl_->in_mem);
      impl_->in_mem = NULL;
    }
    if (impl_->ctx)
      rknn_destroy(impl_->ctx);
    impl_->ctx = 0;
  }
  impl_->outs.clear();
#endif
  impl_->ready = false;
  impl_->sdk.clear();
  impl_->latest.clear();
  impl_->dropped.clear();
  impl_->grids.clear();
  impl_->grid_box.clear();
  impl_->grid_cls.clear();
  impl_->grid_sum.clear();
  impl_->run_cnt = 0;
  impl_->get_cnt = 0;
  impl_->rel_cnt = 0;
  impl_->fail_rga = 0;
  impl_->fail_run = 0;
  // 隔离状态也归零：下一次 init 从"干净机器"开始
  impl_->degraded = false;
  impl_->fail_streak = 0;
  impl_->fail_get = 0;
  impl_->fail_exc = 0;
  impl_->busy = false;
  impl_->busy_since_us = 0;
  impl_->abandoned = false;
  impl_->fault = 0;
  impl_->fault_hang_ms = 0;
}

bool AiEngine::ready() const {
  std::lock_guard<std::mutex> lock(impl_->mtx);
  return impl_->ready;
}

std::string AiEngine::sdk_version() const {
  std::lock_guard<std::mutex> lock(impl_->mtx);
  return impl_->sdk;
}

std::string AiEngine::last_error() const {
  std::lock_guard<std::mutex> lock(impl_->mtx);
  return impl_->err;
}

bool AiEngine::degraded() const {
  std::lock_guard<std::mutex> lock(impl_->mtx);
  return impl_->degraded;
}

bool AiEngine::submit(int channel, const AiRequest &req) {
  {
    std::lock_guard<std::mutex> lock(impl_->mtx);
    if (!impl_->ready || impl_->degraded) {
      // 熔断后不再改 err（每帧一次字符串写没有意义，原因已经在熔断那行日志里）
      if (!impl_->degraded)
        impl_->err = "引擎未就绪（init 未成功）";
      return false;
    }

    // ---- 看门狗：推理线程"卡住不返回"比"一直失败"更危险 ----
    // 它不报错、不打日志，只是永远不产出结果；而且每路还占着 1 个池块。
    // 判据放在 submit()（每路每帧都来），不需要额外线程：
    //   一帧 16~20 ms，超过 3 s 还 busy 就说明不是慢，是驱动/NPU 挂死了。
    const bool hang = impl_->busy && impl_->busy_since_us != 0 &&
                      (NowUs() - impl_->busy_since_us) > kHangTimeoutUs;
    if (!hang) {
      // 深度 1 覆盖式：同一路只留最新一帧。被覆盖的那帧**立刻归还池块**并计入
      // dropped —— 这既防"推理慢时延迟无界增长"，也保证块不会滞留在这里。
      AiRequest &slot = impl_->pending[channel];
      if (slot.src_fd >= 0) {
        slot.frame.Release();
        ++impl_->dropped[channel];
      }
      slot = req;
      impl_->cv.notify_one();
      return true;
    }
  }
  // 熔断在锁外做（TripHang 自己要加锁，还要 detach 线程）
  TripHang(impl_);
  return false;
}

std::shared_ptr<const AiResult> AiEngine::latest(int channel) const {
  std::lock_guard<std::mutex> lock(impl_->mtx);
  std::map<int, std::shared_ptr<const AiResult> >::const_iterator it =
      impl_->latest.find(channel);
  if (it == impl_->latest.end())
    return std::shared_ptr<const AiResult>();
  return it->second;
}

// ============================================================
// 看门狗：推理线程卡死 → 放弃线程 + 熔断
//
// 为什么只能 detach 不能 join：线程正卡在 rknn_run / RGA 里，join 会把调用它的
// **媒体线程**一起冻住 —— 那正是我们要避免的事（视频断流）。detach 的代价是
// 线程可能在任意时刻"复活"，所以 ctx 与输入缓冲一律不销毁（deinit 看 abandoned）。
// ============================================================
void AiEngine::TripHang(Impl *impl) {
  std::map<int, AiRequest> dropped;
  {
    std::lock_guard<std::mutex> lock(impl->mtx);
    if (impl->degraded || !impl->ready)
      return; // 已经被别的通道熔断了
    impl->degraded = true;
    impl->stop = true;
    impl->abandoned = true; // ★ deinit 不许销毁 ctx（线程可能随时用到它）
    dropped.swap(impl->pending);
    impl->latest.clear();
    const uint64_t stuck_ms =
        impl->busy_since_us ? (NowUs() - impl->busy_since_us) / 1000 : 0;
    std::printf("[ai] 看门狗：推理线程单帧已 %llu ms 未返回（阈值 %llu ms）→ "
                "判卡死：放弃该线程、关闭 AI，视频继续透传\n",
                static_cast<unsigned long long>(stuck_ms),
                static_cast<unsigned long long>(kHangTimeoutUs / 1000));
    std::fflush(stdout);
  }
  // 池块归还放锁外（与 worker 的收工路径同口径）
  for (std::map<int, AiRequest>::iterator it = dropped.begin();
       it != dropped.end(); ++it) {
    it->second.frame.Release();
  }
  if (impl->worker.joinable())
    impl->worker.detach();
}

// ============================================================
// 推理线程
//
// 单线程 + 单 context：`rknn_run` 非线程安全，一个 context 也只该有一个使用者
// （DESIGN_AI §4.1）。等待用条件变量，主链 submit() 只做一次入槽 + notify。
// ============================================================
void AiEngine::WorkerMain(Impl *impl) {
  // R3（DESIGN_AI §5.6）：AI 线程 nice +10，把 CPU 让给软解/编码。
  // 只调高不调低，非 root 也能做（提高优先级才需要权限）。
  (void)setpriority(PRIO_PROCESS, 0, 10);

  for (;;) {
    int channel = -1;
    AiRequest req;
    std::map<int, AiRequest> abandoned;

    {
      std::unique_lock<std::mutex> lock(impl->mtx);
      impl->cv.wait(lock, [impl]() { return impl->stop || !impl->pending.empty(); });
      if (impl->stop) {
        // 收工：pending 里还没跑的那几帧要把池块还回去（漏了就是池子慢慢空）
        abandoned.swap(impl->pending);
      } else {
        std::map<int, AiRequest>::iterator it = impl->pending.begin();
        channel = it->first;
        req = it->second;
        impl->pending.erase(it);
        // 看门狗用的"在跑"标记：置在**开始处理前**，清在**处理返回后**
        // （中间任何一次 submit 看到它超过阈值就判卡死）
        impl->busy = true;
        impl->busy_since_us = NowUs();
      }
    }

    if (!abandoned.empty() || channel < 0) {
      // 归还放在锁外：release 会进池子的锁，不该和引擎锁叠在一起
      for (std::map<int, AiRequest>::iterator it = abandoned.begin();
           it != abandoned.end(); ++it) {
        it->second.frame.Release();
      }
      if (channel < 0)
        return;
      continue;
    }

    // ★ 异常兜底（隔离第 ① 层）：ProcessOne 里有 new/vector/string，理论上会抛
    //   bad_alloc；更现实的是将来有人在里面加了解析代码抛异常。C++ 异常**不许**
    //   跨线程边界逃出 thread 入口 —— 那会直接 std::terminate 整个媒体进程。
    try {
      ProcessOne(impl, channel, req);
    } catch (const std::exception &e) {
      const bool tripped = impl->OnFrameFail(Impl::kFailExc, "C++ 异常");
      if (!tripped)
        std::printf("[ai] ch%d 推理线程异常：%s（本帧丢弃）\n", channel, e.what());
    } catch (...) {
      impl->OnFrameFail(Impl::kFailExc, "未知异常");
    }

    // 幂等归还：正常路径已在 RGA 结束后还过（valid()==false），这里只兜异常路径
    req.frame.Release();

    {
      std::lock_guard<std::mutex> lock(impl->mtx);
      impl->busy = false;
      impl->busy_since_us = 0;
    }
  }
}

void AiEngine::ProcessOne(Impl *impl, int channel, AiRequest &req) {
#ifdef EVS_ENABLE_RKNN
  // ---- 0) 测试故障注入（EVS_AI_FAULT；正常环境 fault=0，代价只是两次整数比较）----
  if (impl->fault == 3 && impl->fault_hang_ms > 0) {
    // 模拟"驱动挂死"：把 worker 卡在这里，等 submit() 的看门狗判死（验证第 ③ 层）
    std::this_thread::sleep_for(std::chrono::milliseconds(impl->fault_hang_ms));
  }

  // ---- 1) 预处理：NV12(池块 fd) → RGB888(NPU 输入 dma-buf) ----
  const DstRect rect = ComputeDstRect(impl->cfg.input.letterbox, req.src_w,
                                      req.src_h, impl->in_w, impl->in_h);
  bool passed = false;
  if (impl->fault == 1) {
    passed = false; // 故障注入：假装 RGA 失败（验证熔断）
  } else if (rect.w > 0 && rect.h > 0 && impl->in_mem) {
    // src：池块（NV12 dma-buf）整幅 → dst：NPU 输入缓冲（RGB888 dma-buf）的落笔矩形。
    // stride 一律是**像素**步长（RgaImage 的约定），与 wrapbuffer 的 wstride 语义一致。
    const plat::RgaImage s(req.src_fd, req.src_w, req.src_h, req.src_stride,
                           plat::RgaFormat::NV12);
    const plat::RgaImage d(impl->in_mem->fd, impl->in_w, impl->in_h, impl->in_w,
                           plat::RgaFormat::RGB888);
    passed = impl->pre->blit(s, plat::RgaRect(0, 0, req.src_w, req.src_h), d,
                             plat::RgaRect(rect.x, rect.y, rect.w, rect.h));
  }

  // ★ 池块持有到 RGA 结束就还，**不跨 NPU 持有**（DESIGN_AI §5.4）：RGA 只花
  //   ~1.8 ms，而一次推理 18~25 ms；抱着块等 NPU 会把池子抽干。
  req.frame.Release();

  if (!passed) {
    char why[220];
    if (impl->fault == 1) {
      std::snprintf(why, sizeof(why),
                    "ch%d RGA 预处理失败（故障注入 EVS_AI_FAULT=rga）", channel);
    } else {
      std::snprintf(why, sizeof(why), "ch%d RGA 预处理失败（%s）", channel,
                    impl->pre->last_error().c_str());
    }
    impl->OnFrameFail(Impl::kFailRga, why);
    return;
  }

  // RGA 是设备写、CPU 要读（inputs_set 内部 memcpy）→ 必须 FROM_DEVICE 刷 cache，
  // 否则 CPU 读到陈旧像素（DESIGN_AI §8 坑 7，P0 实测过）
  rknn_mem_sync(impl->ctx, impl->in_mem, RKNN_MEMORY_SYNC_FROM_DEVICE);

  // ---- 2) 推理 ----
  const uint64_t t0 = NowUs();
  int ret = RKNN_SUCC;
  if (impl->fault == 2) {
    ret = -1; // 故障注入：假装 rknn_run 报错（验证熔断）
  } else {
    ret = rknn_inputs_set(impl->ctx, 1, &impl->input);
    if (ret == RKNN_SUCC)
      ret = rknn_run(impl->ctx, NULL);
  }
  const float infer_ms = static_cast<float>(NowUs() - t0) / 1000.0f;
  if (ret != RKNN_SUCC) {
    char why[160];
    std::snprintf(why, sizeof(why), "ch%d rknn 推理失败(ret=%d)", channel, ret);
    impl->OnFrameFail(Impl::kFailRun, why);
    return;
  }

  // ---- 3) 取输出（int8 直读）→ 解码 → 立刻释放 ----
  const uint32_t n_out = static_cast<uint32_t>(impl->outs.size());
  ret = rknn_outputs_get(impl->ctx, n_out, &impl->outs[0], NULL);
  if (ret != RKNN_SUCC) {
    char why[160];
    std::snprintf(why, sizeof(why), "ch%d outputs_get 失败(ret=%d)", channel, ret);
    impl->OnFrameFail(Impl::kFailGet, why);
    return;
  }
  {
    std::lock_guard<std::mutex> lock(impl->mtx);
    ++impl->get_cnt;
  }

  std::shared_ptr<AiResult> res(new AiResult());
  res->ts_ms = req.ts_ms;
  res->infer_ms = infer_ms;

  // 输出 buf 每帧都会变，所以 data 指针每帧重填（scale/zp/尺寸在 init 时固定）
  std::vector<AiGrid> grids(impl->grids);
  for (size_t g = 0; g < grids.size(); ++g) {
    grids[g].box.data =
        static_cast<const int8_t *>(impl->outs[impl->grid_box[g]].buf);
    grids[g].cls.data =
        static_cast<const int8_t *>(impl->outs[impl->grid_cls[g]].buf);
    grids[g].sum.data =
        static_cast<const int8_t *>(impl->outs[impl->grid_sum[g]].buf);
  }

  AiDecodeParams dp;
  dp.conf_threshold = impl->cfg.conf_threshold;
  dp.nms_threshold = impl->cfg.nms_threshold;
  dp.max_det = impl->cfg.max_det;
  dp.class_filter = impl->cfg.class_filter;

  AiDecodeGeom geom;
  geom.src_w = static_cast<float>(req.src_w);
  geom.src_h = static_cast<float>(req.src_h);
  geom.pad_x = rect.pad_x;
  geom.pad_y = rect.pad_y;
  geom.scale_x = rect.scale_x;
  geom.scale_y = rect.scale_y;

  res->boxes = DecodeYolov8(grids, impl->num_cls, dp, geom);

  // ★ 必须与 outputs_get 严格配对：漏一次 = NPU 内部内存逐帧泄漏
  //   （DESIGN_AI §8 坑 3），现象是"内存缓慢上涨"，只有长压测才看得出来。
  const bool released =
      (rknn_outputs_release(impl->ctx, n_out, &impl->outs[0]) == RKNN_SUCC);

  {
    std::lock_guard<std::mutex> lock(impl->mtx);
    if (released)
      ++impl->rel_cnt;
    ++impl->run_cnt;
    res->dropped = impl->dropped[channel];
    // ★ 熔断之后**一律不发布结果**：看门狗放弃的那个线程可能过一会儿"复活"
    //   并跑完手头这一帧，如果这里还写 latest，下游（P3 画框 / 上报）就会拿到
    //   一个冻结的结果一直用下去 —— 那等于没熔断。
    if (!impl->degraded)
      impl->latest[channel] = res;

    // 验收要看的一行日志（DESIGN_AI §7 P2）：infer / 框数 / 丢帧 / 取放配平
    if ((impl->run_cnt % kLogEvery) == 0) {
      std::printf("[ai] ch%d infer=%.1fms det=%zu dropped=%u run=%u "
                  "out=%u/%u rga_fail=%u run_fail=%u\n",
                  channel, infer_ms, res->boxes.size(), res->dropped,
                  impl->run_cnt, impl->get_cnt, impl->rel_cnt, impl->fail_rga,
                  impl->fail_run);
    }
  }
  // 一次成功 → 连续失败清零（熔断判据是"连续"，偶发一帧失败不该累积成熔断）
  impl->OnFrameOk();
#else
  (void)impl;
  (void)channel;
  req.frame.Release();
#endif
}
