#include "module_vpss.h"

#include "MemPool.h"
#include "block_profiler.h"

#include <cctype>
#include <cstdio>
#include <iostream>
#include <new>

namespace {

// 单次放大倍率上限（实测口径，不是猜的）：RGA 探针 2026-12-08 在真实的
// MPP DRM dma-buf 上跑 1.0~7.0× 全部成功（1.2~1.9 ms），8.0× 直接
// `IM_STATUS_FAILED(EIO)`（240×134 → 1920×1080 被驱动拒单）。
// 留一点余量取 7.0；再往上要靠"变倍后再变倍"或让采集端出更小的 ROI。
const double kMaxZoomRatio = 7.0;

// 建议上限：超过 4× 时 1080p 的 ROI 已小于 480×270，画质（尤其动态场景）
// 取决于源传感器能分辨的细节，软件上再放大只是插值放大噪点 → 只告警不拒绝。
const double kZoomWarnRatio = 4.0;

// 4:2:0 要求 ROI 的 x/y/w/h 都是偶数（RGA Precheck 会挡，挡了就整帧失败）
inline int even_down(int v) { return v & ~1; }

// FrameBuffer → plat::RgaImage（与 module_osd.cpp 里同名函数一致）：
//   ★ stride 语义换算 —— FrameBuffer::stride[0] 对 NV12/YUV420P 是**像素**步长，
//   对 BGR888 是**字节**步长（stride_w*3），而 plat::RgaImage::stride 一律是像素。
plat::RgaImage RgaImageOf(const FrameBuffer &fb)
{
  plat::RgaFormat fmt = plat::RgaFormat::UNKNOWN;
  switch (fb.fmt)
  {
  case PixelFormat::FMT_NV12: fmt = plat::RgaFormat::NV12; break;
  case PixelFormat::FMT_YUV420P: fmt = plat::RgaFormat::YUV420P; break;
  case PixelFormat::FMT_BGR888: fmt = plat::RgaFormat::BGR888; break;
  default: break;
  }
  const int stride =
      (fb.fmt == PixelFormat::FMT_BGR888) ? fb.stride[0] / 3 : fb.stride[0];
  return plat::RgaImage(fb.fd(), fb.width, fb.height, stride, fmt);
}

// 配置字符串统一转小写，容忍 YUV420P / yuv420p / I420 等写法
std::string lower(const std::string &s) {
  std::string r(s);
  for (size_t i = 0; i < r.size(); ++i) {
    r[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(r[i])));
  }
  return r;
}

// 像素格式转名字，只用于日志
const char *fmt_name(PixelFormat fmt) {
  switch (fmt) {
  case PixelFormat::FMT_NV12:
    return "nv12";
  case PixelFormat::FMT_YUV420P:
    return "yuv420p";
  case PixelFormat::FMT_YUV422:
    return "yuv422p";
  case PixelFormat::FMT_BGR888:
    return "bgr888";
  default:
    return "keep";
  }
}

// 解析 dst_fmt 字段。ok=false 表示取值不在已知集合里（调用方据此保留原值）
PixelFormat parse_fmt(const std::string &s, bool &ok) {
  ok = true;
  const std::string v = lower(s);
  // 空 / none / keep 都表示"不转码，只做叠加"
  if (v.empty() || v == "none" || v == "keep")
    return PixelFormat::FMT_UNKNOWN;
  if (v == "nv12")
    return PixelFormat::FMT_NV12;
  if (v == "yuv420p" || v == "i420")
    return PixelFormat::FMT_YUV420P;
  // 注意：FMT_YUV422 的实际布局是三平面 YUV422P(I422)，不是打包的 YUYV/UYVY
  if (v == "yuv422" || v == "yuv422p" || v == "i422")
    return PixelFormat::FMT_YUV422;
  if (v == "bgr888" || v == "bgr")
    return PixelFormat::FMT_BGR888;
  ok = false;
  return PixelFormat::FMT_UNKNOWN;
}

} // namespace

// running_ 是 std::atomic<bool>，默认构造不写值（C++14），必须显式初始化，
// 否则内存里的脏值会让 start() 里 running_.exchange(true) 直接返回 true，线程起不来
VpssNode::VpssNode() : running_(false), zoom_pending_(false), zoom_backend_(0) {}

VpssNode::~VpssNode()
{
  stop();
  // stop() 在"从未 start 过"时提前返回，环也得还（否则配置了变倍但没起来的实例会漏）
  release_out_frames();
}

void VpssNode::start()
{
  if (running_.exchange(true))
    return;

  // 1. 按配置准备处理能力（失败只降级为透传，不中断链路）
  //    顺序不能反：open_zoom() 决定 zoom_enabled_，而 open_preprocessor() 里
  //    的 need_process_ 要把它算进去 —— 否则"只配了 zoom"会被判成纯透传。
  if (enable_)
  {
    open_zoom();
    open_preprocessor();
  }
  else
    std::cout << "[" << get_full_name()
              << "] enable=false，本节点纯透传（不改帧、不建输出帧）" << std::endl;

  // 2. 启动线程
  thread_ = std::thread(&VpssNode::run, this);
  std::cout << "[" << get_full_name() << "] Vpss Node Started." << std::endl;
}

void VpssNode::stop()
{
  if (!running_.exchange(false))
    return;

  // 队列阻塞由 getBlock(100ms) 超时兜底（与 PrintNode 同款），无需额外唤醒
  if (thread_.joinable())
  {
    thread_.join();
  }

  // 只关状态，不动叠加项：允许 stop 后再 start（会重新 open）
  pre_.close();
  pre_opened_ = false;

  // 输出帧归本节点所有（不挂在块的槽位上）→ 必须在这里自己还
  release_out_frames();
  rga_.reset();
  zoom_enabled_ = false;

  std::cout << "[" << get_full_name() << "] Vpss Node Stopped." << std::endl;
}

void VpssNode::create(int channel_id, const std::string &name)
{
  channel_id_ = channel_id;
  m_name = name + std::to_string(channel_id);
  // 中间节点：消费上游传下来的块，与 PushNode / PrintNode 一致用 USER 队列
  m_queue.InitQueue(m_name, 20, pool::QueueType::USER);
}
void VpssNode::set_data(const char *config_str)
{
  std::lock_guard<std::mutex> lock(cfg_mtx_);
  // 1. 判空保护
  if (!config_str)
  {
    std::cerr << "Config string is null!" << std::endl;
    return;
  }

  try
  {
    // 2. 解析 JSON：只认 {"vpss": {...}} 这一层，
    //    避免和同一份配置里的 push / print 段混在一起
    json j = json::parse(config_str);
    if (!j.contains("vpss") || !j["vpss"].is_object())
    {
      std::cout << "[VpssNode] 配置中没有 vpss 段，保持默认（enable=false，纯透传）"
                << std::endl;
      return;
    }

    json p = j["vpss"];
    cfg_ = p;

    // 3. 开关与槽位名
    enable_ = p.value("enable", enable_);
    src_slot_ = p.value("src_slot", src_slot_);
    out_slot_ = p.value("out_slot", out_slot_);
    if (src_slot_.empty() || out_slot_.empty())
    {
      std::cerr << "[VpssNode] src_slot/out_slot 不能为空（\"" << src_slot_
                << "\" / \"" << out_slot_ << "\"），回退默认 nv12 / vpss_out"
                << std::endl;
      src_slot_ = "nv12";
      out_slot_ = "vpss_out";
    }

    // 4. 输出格式与 stride 对齐
    bool fmt_ok = true;
    const std::string dst_fmt_str = p.value("dst_fmt", std::string(""));
    dst_fmt_ = parse_fmt(dst_fmt_str, fmt_ok);
    if (!fmt_ok)
    {
      std::cerr << "[VpssNode] dst_fmt 取值非法: \"" << dst_fmt_str
                << "\"，可选 nv12 / yuv420p / yuv422 / bgr888 / \"\"，回退不转码"
                << std::endl;
      dst_fmt_ = PixelFormat::FMT_UNKNOWN;
    }

    align_ = p.value("align", align_);
    if (align_ <= 0)
    {
      std::cerr << "[VpssNode] align 取值非法: " << align_ << "，回退 16"
                << std::endl;
      align_ = 16;
    }

    // 4.1 src_slot == out_slot 表示"原地叠加"（源和目标共用一块内存），
    //     只有不转码时才成立：要转码必须另开一块，否则一边读一边写会把数据搅乱
    if (src_slot_ == out_slot_ && dst_fmt_ != PixelFormat::FMT_UNKNOWN)
    {
      std::cerr << "[VpssNode] src_slot 与 out_slot 同名时不能转码（dst_fmt="
                << fmt_name(dst_fmt_) << "），输出槽位回退 "
                << (src_slot_ == "vpss_out" ? "vpss_out_b" : "vpss_out")
                << std::endl;
      out_slot_ = (src_slot_ == "vpss_out") ? "vpss_out_b" : "vpss_out";
    }

    // 5. 叠加相关（字体 / 画框 / 文本）整段交给 pre::PreprocessConfig：
    //    这里只缓存原始 JSON，start() 里交给 ImagePreprocessor::parse_config 解析，
    //    本节点不重复实现一遍字段映射（改格式只改 preprocess 一处）
    pre_json_.clear();
    if (p.contains("preprocess"))
      pre_json_ = p["preprocess"].dump();

    // 6. 电子变倍：{"ratio": 1.0~7.0, "cx": 0~1, "cy": 0~1}
    //    取值范围都不是拍脑袋：ratio 上限来自 RGA 探针（7× 可用 / 8× 驱动拒单），
    //    cx/cy 是归一化中心（0 = 左边/上边，1 = 右边/下边，0.5 = 正中）。
    //    任一字段非法 → 该字段单独回退默认值并告警，不整段作废（联调时最怕
    //    "改错一个数结果整段配置静默失效"）。
    if (p.contains("zoom"))
    {
      if (!p["zoom"].is_object())
      {
        std::cerr << "[VpssNode] zoom 必须是对象 {ratio,cx,cy}，已忽略"
                  << std::endl;
      }
      else
      {
        const json &z = p["zoom"];
        const double ratio = z.value("ratio", zoom_ratio_);
        const double cx = z.value("cx", zoom_cx_);
        const double cy = z.value("cy", zoom_cy_);
        if (ratio < 1.0 || ratio > kMaxZoomRatio)
        {
          std::cerr << "[VpssNode] zoom.ratio 取值非法: " << ratio << "（合法 1.0~"
                    << kMaxZoomRatio << "，实测 8× 会被 RGA 驱动拒单），回退 1.0"
                    << std::endl;
          zoom_ratio_ = 1.0;
        }
        else
        {
          // >4× 只告警不拒绝：1080p 源下 ROI 已小于 480×270，画质主要取决于源细节
          if (ratio > kZoomWarnRatio)
            std::cerr << "[VpssNode] zoom.ratio=" << ratio
                      << " 偏大：ROI 只剩源帧的 1/" << ratio << "（1080p 即约 "
                      << static_cast<int>(1920 / ratio) << "x"
                      << static_cast<int>(1080 / ratio)
                      << "），动态场景会明显发糊（建议 ≤4.0）" << std::endl;
          zoom_ratio_ = ratio;
        }
        if (cx < 0.0 || cx > 1.0)
        {
          std::cerr << "[VpssNode] zoom.cx 取值非法: " << cx
                    << "（合法 0~1，归一化横坐标），回退 0.5" << std::endl;
          zoom_cx_ = 0.5;
        }
        else
        {
          zoom_cx_ = cx;
        }
        if (cy < 0.0 || cy > 1.0)
        {
          std::cerr << "[VpssNode] zoom.cy 取值非法: " << cy
                    << "（合法 0~1，归一化纵坐标），回退 0.5" << std::endl;
          zoom_cy_ = 0.5;
        }
        else
        {
          zoom_cy_ = cy;
        }
      }
    }

    // 7. 自持输出帧数（环形深度）。下限 2 是刚需：1 帧时本帧会覆盖上一帧还没被
    //    下游取走的数据；上限 32 只是防手抖写个 1000 把内存吃光。
    out_ring_size_ = p.value("out_frames", out_ring_size_);
    if (out_ring_size_ < 2 || out_ring_size_ > 32)
    {
      std::cerr << "[VpssNode] out_frames 取值非法: " << out_ring_size_
                << "（合法 2~32），回退 12" << std::endl;
      out_ring_size_ = 12;
    }

    // 7.1 热更的"期望值"以配置为起点：run 线程第一次 reconcile_zoom() 就是空操作，
    //     之后通信指令改的只是期望值（配置里的这三个数不再被读）。
    {
      std::lock_guard<std::mutex> lock(zoom_mtx_);
      zoom_want_ratio_ = zoom_ratio_;
      zoom_want_cx_ = zoom_cx_;
      zoom_want_cy_ = zoom_cy_;
    }
    zoom_pending_.store(false);

    std::cout << "[VpssNode] 配置已加载: enable=" << (enable_ ? "true" : "false")
              << " src_slot=" << src_slot_ << " out_slot=" << out_slot_
              << " dst_fmt=" << fmt_name(dst_fmt_) << " align=" << align_
              << " zoom=" << zoom_ratio_ << "(center=" << zoom_cx_ << ","
              << zoom_cy_ << ") out_frames=" << out_ring_size_
              << (pre_json_.empty() ? "" : " (含 preprocess 叠加配置)")
              << std::endl;
  }
  catch (const json::parse_error &e)
  {
    // 6. 捕获解析异常，防止崩溃
    std::cerr << "JSON Parse Error: " << e.what() << std::endl;
  }
  catch (const json::type_error &e)
  {
    std::cerr << "JSON Type Error: " << e.what() << std::endl;
  }
}

// ==========================================
// 运行期热更（2026-12-09，通信指令 zoom.ratio 的落点）
//
// 三个 hot_* 的全部职责：**校验 + 写下期望值 + 置 pending**。
// 真正的开销（建 RGA、改 need_process_）在 run 线程的 reconcile_zoom() 里做 ——
// 那些是"能力位"，只有流水线线程改了才不会被自己读到半状态。
// ==========================================
bool VpssNode::hot_set_zoom(double ratio, double cx, double cy, std::string *err)
{
  if (err != NULL)
    err->clear();

  // 1. 节点没启用（配置 enable=false）时变倍无处可落：直接拒，别让调用方以为成功
  if (!enable_)
  {
    if (err != NULL)
      *err = "本节点 enable=false（vpss 纯透传），变倍命令被拒；"
             "请先把 config/node.json 的 vpss.enable 设为 true（这一项不支持运行期改）";
    return false;
  }

  // 2. 取值范围（与 set_data 的口径一致：ratio 上限来自 RGA 实测 7×）
  if (!(ratio >= 1.0) || !(ratio <= kMaxZoomRatio))
  {
    if (err != NULL)
      *err = "zoom.ratio 必须在 1.0 ~ " + std::to_string(kMaxZoomRatio) +
             " 之间（当前 " + std::to_string(ratio) +
             "；8× 会被 RGA 驱动拒单）";
    return false;
  }
  // NaN 也挡住：!(x >= 0) 对 NaN 为真（写成 x < 0 会放 NaN 进来）
  if (!(cx >= 0.0) || !(cx <= 1.0) || !(cy >= 0.0) || !(cy <= 1.0))
  {
    if (err != NULL)
      *err = "zoom.cx / zoom.cy 必须在 0 ~ 1（归一化中心，0.5 = 正中）";
    return false;
  }

  // 3. 后端已确认不可用 → 拒单（否则"命令成功但画面不变"，最难查）
  if (ratio > 1.0 + 1e-9 && zoom_backend_.load() == 2)
  {
    if (err != NULL)
      *err = "RGA 后端不可用（详见节点日志的\"电子变倍不可用\"一行），变倍命令被拒";
    return false;
  }

  // 4. 接受：写期望值 + 叫醒 run 线程（下一帧开头落地）
  {
    std::lock_guard<std::mutex> lock(zoom_mtx_);
    zoom_want_ratio_ = ratio;
    zoom_want_cx_ = cx;
    zoom_want_cy_ = cy;
  }
  zoom_pending_.store(true);

  std::cout << "[" << get_full_name() << "] 热更: zoom ratio=" << ratio
            << " center=(" << cx << "," << cy << ")"
            << (ratio > 1.0 + 1e-9 ? "（下一帧生效）" : "（关闭变倍，下一帧生效）")
            << (ratio > kZoomWarnRatio ? " —— >4× 时 ROI 已很小，动态场景会发糊" : "")
            << std::endl;
  return true;
}

bool VpssNode::hot_apply_patch(const std::string &patch_json, std::string *err)
{
  if (err != NULL)
    err->clear();

  json patch;
  try
  {
    patch = json::parse(patch_json);
  }
  catch (const std::exception &e)
  {
    if (err != NULL)
      *err = std::string("patch: 不是合法 JSON: ") + e.what();
    return false;
  }
  if (!patch.is_object())
  {
    if (err != NULL)
      *err = "patch: 顶层必须是对象";
    return false;
  }
  if (!patch.contains("zoom"))
  {
    // 整节点 enable / dst_fmt 这些**不进热更**：一关 vpss 就会让
    // push.src_slot="vpss_out" 取不到帧（回退全幅 + 告警），属于改链路而不是改参数。
    if (err != NULL)
      *err = "patch: vpss 只支持 {\"zoom\":{\"ratio\":…}}；整节点开关 / dst_fmt 请改 config/node.json";
    return false;
  }
  if (!patch["zoom"].is_object())
  {
    if (err != NULL)
      *err = "patch: zoom 必须是对象 {ratio,cx,cy}";
    return false;
  }

  // 没给的字段沿用当前期望值 —— 通信指令 zoom.ratio 只给 ratio，就是这么进来的
  double ratio = 1.0;
  double cx = 0.5;
  double cy = 0.5;
  {
    std::lock_guard<std::mutex> lock(zoom_mtx_);
    ratio = zoom_want_ratio_;
    cx = zoom_want_cx_;
    cy = zoom_want_cy_;
  }
  try
  {
    const json &z = patch["zoom"];
    ratio = z.value("ratio", ratio);
    cx = z.value("cx", cx);
    cy = z.value("cy", cy);
  }
  catch (const json::type_error &e)
  {
    if (err != NULL)
      *err = std::string("patch: zoom 字段类型不对: ") + e.what();
    return false;
  }
  return hot_set_zoom(ratio, cx, cy, err);
}

double VpssNode::hot_zoom_ratio() const
{
  std::lock_guard<std::mutex> lock(zoom_mtx_);
  return zoom_want_ratio_;
}

const char *VpssNode::hot_zoom_backend() const
{
  switch (zoom_backend_.load())
  {
  case 1:
    return "ready";
  case 2:
    return "unavailable";
  default:
    return "unknown";
  }
}

// need_process_ 的唯一算法（两处共用：open_preprocessor / reconcile_zoom）。
// 为什么抽出来：这个表达式漏一项就是"配了没反应"的静默降级
// （BUG_CASES B55 就是漏了 zoom_enabled_），两个地方各写一遍迟早再漏一次。
void VpssNode::recompute_need_process()
{
  need_process_ = zoom_enabled_ || (dst_fmt_ != PixelFormat::FMT_UNKNOWN) ||
                  !pre_cfg_.boxes.empty() || !pre_cfg_.texts.empty();
}

// 把期望值落地（只在 run 线程调用，帧边界处）。
//
// 三种情况：
//   ① ratio<=1：关变倍 → 回到透传（out_slot 每帧借用源帧，下游取到的仍是本帧全幅）
//   ② ratio>1 且当前没开：open_zoom() 建 RGA + 判后端，然后重算 need_process_
//   ③ ratio>1 且已开：只换倍率/中心，下一帧的 blit 直接用新值
void VpssNode::reconcile_zoom()
{
  if (!enable_)
  {
    zoom_pending_.store(false);
    return;
  }

  double ratio = 1.0;
  double cx = 0.5;
  double cy = 0.5;
  {
    std::lock_guard<std::mutex> lock(zoom_mtx_);
    ratio = zoom_want_ratio_;
    cx = zoom_want_cx_;
    cy = zoom_want_cy_;
  }

  const bool want = (ratio > 1.0 + 1e-9);
  const bool was_enabled = zoom_enabled_;

  if (!want)
  {
    zoom_enabled_ = false;
    recompute_need_process();
    if (was_enabled)
      std::cout << "[" << get_full_name() << "] 热更: zoom.ratio=" << ratio
                << " → 变倍已关闭（本节点切回透传：\"" << out_slot_
                << "\" 每帧借用源帧，下游照常取得到本帧的全幅画面）"
                << std::endl;
    return;
  }

  zoom_ratio_ = ratio;
  zoom_cx_ = cx;
  zoom_cy_ = cy;
  if (!zoom_enabled_)
    open_zoom(); // 内部按需建 RGA，并置 zoom_backend_
  recompute_need_process();

  if (zoom_enabled_)
    std::cout << "[" << get_full_name() << "] 热更: zoom ratio=" << zoom_ratio_
              << " center=(" << zoom_cx_ << "," << zoom_cy_ << ") 已生效（后端="
              << rga_->backend() << "）" << std::endl;
  // 后端不可用时 open_zoom() 已经打过一行原因，这里不再重复
}

void VpssNode::open_zoom()
{
  zoom_enabled_ = (zoom_ratio_ > 1.0 + 1e-9);
  if (!zoom_enabled_)
  {
    // 没配变倍：后端状态保持"未知"（open_zoom 根本不碰 RGA）——
    // 命令要开变倍时才在 reconcile_zoom() 里建实例并判可用性。
    return;
  }

  // 1. 建 RGA 实例。CreateRga() **不会返回 NULL**，但后端可能不可用
  //   （非 rk3588 编的是 null_rga.cpp；BUILD_RGA=OFF 同理）→ ready()==false。
  rga_.reset(plat::CreateRga());
  if (!rga_ || !rga_->ready())
  {
    zoom_enabled_ = false;
    zoom_backend_.store(2); // 已确认不可用：hot_set_zoom 据此诚实拒单
    std::cerr << "[" << get_full_name() << "] 电子变倍不可用（RGA 后端="
              << (rga_ ? rga_->backend() : "null")
              << "），本次按 ratio=1.0 处理：不改帧、不加内存；"
                 "注意 push.src_slot 必须指回 nv12，否则下游取不到帧"
              << std::endl;
    return;
  }
  zoom_backend_.store(1);

  std::cout << "[" << get_full_name() << "] 电子变倍已就绪: ratio=" << zoom_ratio_
            << " 中心=(" << zoom_cx_ << "," << zoom_cy_ << ") 后端="
            << rga_->backend() << " 输出帧=" << out_ring_size_ << "(环形，约 "
            << (out_ring_size_ * 1920 * 1080 * 3 / 2 / 1024 / 1024)
            << " MiB@1080p) 一条 blit 完成 裁+放+色转，CPU 不碰像素"
            << std::endl;
}

void VpssNode::open_preprocessor()
{
  // 1. "preprocess" 段 -> pre::PreprocessConfig
  //    TODO(pre)：ImagePreprocessor::parse_config 目前是框架占位（固定返回 false
  //    且不改动 out），所以这段现在不会生效，节点只按 dst_fmt_/align_ 走转码。
  //    它实现之后这里不用改：把字体/画框/文本写在 "vpss": {"preprocess": {...}} 里即可。
  if (!pre_json_.empty())
  {
    pre::PreprocessConfig parsed;
    if (pre::ImagePreprocessor::parse_config(pre_json_.c_str(), "preprocess", parsed))
      pre_cfg_ = parsed;
    else
      std::cerr << "[VpssNode] preprocess 段解析失败（parse_config 尚未实现或配置有误），"
                   "按默认叠加配置继续"
                << std::endl;
  }

  // 2. "vpss" 段里的字段优先级最高：这一路最终输出什么格式由它决定
  pre_cfg_.dst_fmt = dst_fmt_;
  pre_cfg_.align = align_;

  // 3. 既没配变倍、也没配转码/叠加项时，没必要每帧多拷一份：直接透传
  recompute_need_process();
  if (!need_process_)
  {
    std::cout << "[" << get_full_name()
              << "] 未配置 zoom / dst_fmt / 叠加项，本节点纯透传" << std::endl;
    return;
  }

  // 3.1 只配了变倍（没配转码/叠加）：不需要预处理门面，process_frame 走纯 RGA。
  //     这一步不加就会出现"变倍已就绪，但 pre_.open() 失败 → pre_opened_=false
  //     → run() 判成透传 → 画面根本没变"的静默降级。
  if (zoom_enabled_ && dst_fmt_ == PixelFormat::FMT_UNKNOWN &&
      pre_cfg_.boxes.empty() && pre_cfg_.texts.empty())
  {
    std::cout << "[" << get_full_name()
              << "] 只配了电子变倍，不启用 CPU 预处理门面（纯 RGA 通路）"
              << std::endl;
    return;
  }

  // 4. 打开预处理门面（失败只降级，不把整条链路拖死）
  const pre::PreStatus st = pre_.open(pre_cfg_);
  if (st != pre::PreStatus::OK)
  {
    pre_opened_ = false;
    std::cerr << "[" << get_full_name() << "] 预处理初始化失败: "
              << pre::pre_status_str(st) << "（本节点退化为纯透传，不影响上下游）"
              << std::endl;
    return;
  }

  pre_opened_ = true;
  std::cout << "[" << get_full_name() << "] 预处理已就绪: dst_fmt=" << fmt_name(dst_fmt_)
            << " align=" << align_ << " boxes=" << pre_cfg_.boxes.size()
            << " texts=" << pre_cfg_.texts.size() << std::endl;
}

void VpssNode::run()
{
  while (running_.load())
  {
    // 0. 热更落地（帧边界）：通信指令改的只是"期望值"，能力位（RGA 实例 /
    //    need_process_ / zoom_enabled_）必须由本线程改 —— 见 hot_set_zoom 的注释。
    //    exchange(false) 保证一次 pending 只落地一次；新命令在落地过程中到达
    //    也不会丢（下一次循环还会看到 true）。
    if (zoom_pending_.exchange(false))
      reconcile_zoom();

    pool::MemBlock *block = m_queue.getBlock(100);
    if (!block)
      continue;

    // 纯透传：未启用 / 没配任何处理项 / 需要的后端全都不可用。
    // 这条路径零拷贝、零额外内存，所以本节点接进链路后行为与不接完全一致。
    //   注意判据不是"pre_opened_"单独一项：只配变倍时预处理门面本来就不开
    //   （pre_opened_==false），只看它会把变倍帧全判成透传。
    if (!enable_ || !need_process_ || (!pre_opened_ && !zoom_enabled_))
    {
      // 但 out_slot_ 的"每帧都在"契约不能断（BUG_CASES B58）：
      //   变倍从 2.0 热更回 1.0 就走到这里，若这帧不挂，块上会残留上一轮的
      //   FrameRef（指向变倍环里某一帧，内容永远停在关变倍那一刻）→ 下游逐帧
      //   读到同一张旧图 = 推流卡在最后一帧；而下游不会告警（它取到了帧）。
      if (enable_)
        mount_src_as_output(block);

      push_input_pipe(block);
      m_queue.release(block);
      continue;
    }

    // 1. 取上游源帧（ViNode 写的就是 "nv12" 槽位）
    FrameBuffer *src = get_src_frame(block);
    if (!src)
    {
      if (!warned_no_src_)
      {
        warned_no_src_ = true;
        std::cerr << "[" << get_full_name() << "] 块上没有 \"" << src_slot_
                  << "\" 槽位的源帧（上游不是 ViNode，或槽位名配错），本帧跳过"
                  << std::endl;
      }
      m_queue.release(block);
      continue;
    }

    // 2. 本节点耗时统计：开始时间戳（拿到帧之后、处理之前）
    profile::NodeProfiler *profiler = profile::get_profiler(block);
    if (profiler)
      profiler->begin(m_name);

    // 3. 取本轮用的输出帧（节点自持环形），然后交给具体实现
    FrameBuffer *dst = next_out_frame(block, *src);
    if (!dst && !warned_no_dst_)
    {
      warned_no_dst_ = true;
      std::cerr << "[" << get_full_name() << "] 输出帧不可用（分配失败），本帧跳过"
                << std::endl;
    }
    const bool ok = (dst != nullptr) && process_frame(block, src, dst);

    // 结束时间戳必须写在 push / release 之前，否则会把下游等待时间算进本节点
    if (profiler)
      profiler->end(m_name);

    if (!ok)
    {
      if (!warned_proc_fail_)
      {
        warned_proc_fail_ = true;
        std::cerr << "[" << get_full_name()
                  << "] 本帧处理失败，丢弃该帧（后续失败不再重复打印）" << std::endl;
      }
      // 失败分支同样必须归还（P0-3）：否则池子被逐帧抽干，整条链路静默停摆
      m_queue.release(block);
      continue;
    }

    ++frame_no_;
    push_input_pipe(block);
    m_queue.release(block);
    fflush(stdout);
  }
}

FrameBuffer *VpssNode::get_src_frame(pool::MemBlock *block)
{
  if (!block || !block->_memMeta)
    return nullptr;
  return block->_memMeta->data<FrameBuffer *>(src_slot_);
}

// ==========================================
// 透传时的输出挂载：out_slot_ ← 借用本帧源帧（零拷贝）
//
// 只在 run() 的透传分支调用（变倍关闭 / 没配处理项 / 后端不可用）。
// 三条约定：
//   1. 用 FrameRef 而不是 set_ptr(src)：源帧的所有者是块的 src_slot_ 槽位，
//      转移所有权会与它双重 delete（见 MemMeta.h 的"槽位即所有权"）；
//   2. src_slot_ == out_slot_（配置成原地叠加）时什么都不做 —— 同一个槽位
//      再挂一份借用视图等于把源槽位改成借用型，源帧立刻失去所有者（泄漏）；
//   3. 每帧都挂一次（开销 = 一次 tiny new/delete，与变倍路径同款），
//      这样下游无论何时取都拿到**本帧**，池化块上不会留下过期槽位。
// ==========================================
void VpssNode::mount_src_as_output(pool::MemBlock *block)
{
  if (!block || !block->_memMeta)
    return;
  if (src_slot_ == out_slot_)
    return;
  FrameBuffer *src = get_src_frame(block);
  if (!src)
    return;
  block->_memMeta->set_ptr(out_slot_, new FrameRef(src));
}

// ==========================================
// 输出帧：节点自持的 out_frames 帧环形（2026-12-08 从"每块一份"改过来）
//
// 为什么改：老的"每块挂一份"虽然最安全（多块同时在飞也不会互相踩内存），但
// 代价是**池子里每一块都被撑出一份 1080p**：64 块 × 2.97 MiB ≈ 190 MiB 常驻
// RSS（MemManager::MemInit 给每块只分配一份 "nv12"，输出帧是节点自己加挂的）。
// 用在"偶尔开一下变倍"的节点上不划算。
//
// 环形的正确性前提：**环深 ≥ 单链路同时在飞帧数**。飞出去的帧数由各节点队列
// 深度决定（本节点 USER 队列 20 + 下游队列 20，config 的 queue_depth 目前
// 尚未接线），默认 12 与 30 fps 实际链路（在飞 3~5 帧）差一个数量级；
// 真的压到溢出时的表现是"下游偶尔看到一帧更新的画面"，不是崩溃。
// 要更保险就调大 out_frames（内存线性增长），要省内存就调小。
// ==========================================
void VpssNode::release_out_frames()
{
  for (size_t i = 0; i < out_frames_.size(); ++i)
    delete out_frames_[i];
  out_frames_.clear();
  out_index_ = 0;
  out_w_ = 0;
  out_h_ = 0;
  out_fmt_ = PixelFormat::FMT_UNKNOWN;
}

FrameBuffer *VpssNode::next_out_frame(pool::MemBlock *block, const FrameBuffer &src)
{
  // 变倍路径恒定输出 NV12：
  //   · RGA3 在本板**不能**写 YUV420P 目标（三平面只能跑 RGA2E core4，dma-buf 映射失败，
  //     见 rga_interface.h 枚举注释）；· 编码器 / 录制 / OSD 都按 NV12 走。
  // 非变倍路径保持原语义：配了 dst_fmt 就按它，没配就跟随源帧。
  const PixelFormat fmt =
      zoom_enabled_ ? PixelFormat::FMT_NV12
                    : ((dst_fmt_ == PixelFormat::FMT_UNKNOWN) ? src.fmt : dst_fmt_);

  // 源尺寸/输出格式变了（切分辨率 / 热更配置）→ 整环重建
  if (out_frames_.empty() || src.width != out_w_ || src.height != out_h_ ||
      fmt != out_fmt_)
  {
    release_out_frames();
    out_w_ = src.width;
    out_h_ = src.height;
    out_fmt_ = fmt;

    for (int i = 0; i < out_ring_size_; ++i)
    {
      FrameBuffer *frame = new (std::nothrow) FrameBuffer;
      if (!frame)
        break;
      if (!frame->Allocate(out_w_, out_h_, out_fmt_, align_))
      {
        std::cerr << "[" << get_full_name() << "] 输出帧分配失败: " << out_w_ << "x"
                  << out_h_ << " " << fmt_name(out_fmt_) << std::endl;
        delete frame;
        break;
      }
      out_frames_.push_back(frame);
    }

    if (out_frames_.empty())
      return nullptr;

    std::cout << "[" << get_full_name() << "] 输出帧环: " << out_frames_.size()
              << " x " << out_w_ << "x" << out_h_ << " " << fmt_name(out_fmt_)
              << "(stride=" << out_frames_[0]->stride[0]
              << " stride1=" << out_frames_[0]->stride[1] << ") 槽位=" << out_slot_
              << " fd=" << out_frames_[0]->fd() << std::endl;
  }

  FrameBuffer *dst = out_frames_[out_index_];
  out_index_ = (out_index_ + 1) % out_frames_.size();
  // 时间戳沿用上游：下游要按帧时间戳做同步时不用再找源帧
  dst->timestamp_ms = src.timestamp_ms;

  // 挂到块的槽位上供下游按名字取（MemMeta::frame() 认这种借用型）：
  //   · 用 FrameRef 而不是直接 set_ptr(dst) —— 槽位即所有权，直接挂会让
  //     MemMeta::clear() 与本节点的 release_out_frames() 双重 delete；
  //   · 每帧重新 set_ptr 一次，开销是一次 tiny malloc + delete（旧包装体），
  //     相对 1.7 ms 的 blit 可忽略。
  if (block && block->_memMeta)
    block->_memMeta->set_ptr(out_slot_, new FrameRef(dst));

  return dst;
}

// 变倍 ROI：以 (cx,cy)（归一化）为中心、宽高为 src/ratio 的矩形。
// 三条硬约束都在这里保证，调用方不用再管：
//   1. 4:2:0 的 x/y/w/h 必须偶数（RGA Precheck 会挡，挡了就是整帧 IM_STATUS_FAILED）；
//   2. 矩形必须落在帧内（越界同样被 Precheck 拒）；
//   3. 至少 2x2（1 像素宽的 ROI 对 4:2:0 无意义）。
plat::RgaRect VpssNode::ZoomRoi(int src_w, int src_h, double ratio, double cx,
                               double cy)
{
  if (src_w < 2 || src_h < 2 || ratio <= 1.0)
    return plat::RgaRect(0, 0, 0, 0);

  // 优先按"不超过源尺寸"的一侧取整：ratio=2 的 1920x1080 → 960x540
  int w = even_down(static_cast<int>(src_w / ratio + 0.5));
  int h = even_down(static_cast<int>(src_h / ratio + 0.5));
  if (w < 2)
    w = 2;
  if (h < 2)
    h = 2;
  if (w > even_down(src_w))
    w = even_down(src_w);
  if (h > even_down(src_h))
    h = even_down(src_h);

  // 中心对齐：cx=0.5 时 x = (src_w - w) / 2，天然偶数（src_w、w 都是偶数）
  int x = static_cast<int>(cx * src_w - w * 0.5 + 0.5);
  int y = static_cast<int>(cy * src_h - h * 0.5 + 0.5);
  x = even_down(x);
  y = even_down(y);

  // 夹紧（贴着边缘取景是合法用法：cx=0 想看的正是左边）
  const int x_max = even_down(src_w - w);
  const int y_max = even_down(src_h - h);
  if (x < 0)
    x = 0;
  if (y < 0)
    y = 0;
  if (x > x_max)
    x = x_max;
  if (y > y_max)
    y = y_max;

  return plat::RgaRect(x, y, w, h);
}

// ==========================================
// 本节点真正干活的地方：电子变倍（+ 可选的 CPU 叠加）
//
// 主路径只有一行硬件调用：
//   rga_->blit(源帧的 ROI, 目标帧的整幅)
// 一条 RGA improcess 同时完成 裁 ROI + 放大 + 色转，CPU 完全不碰像素
// （实测 1.7 ms/帧@1080p，见 TESTLOG 2026-12-08 探针）。
//
// 为什么"变倍"不需要 RGA 里的专用函数：blit 的语义就是
// `src.srect → dst.drect`，两边尺寸不同即为缩放 —— 加一个 zoom() 原语只会让
// 每个平台都多实现一遍（rga_interface.h 的"只有两个原语"纪律）。
//
// 失败语义（与 run() 约定一致）：
//   · 平台根本没有 RGA → open_zoom() 已把 zoom_enabled_ 置 false，走不到这里；
//   · 单帧 blit 失败（越界 / 驱动忙 / 内存映射）→ 返回 false，run() 丢弃该帧
//     并打印一次原因；不会把坏数据推给编码器（花屏比丢帧更难查）。
//   · 变倍成功但叠加失败 → 只告警一次，**不丢帧**：变倍后的画面本身是有效的。
// ==========================================
bool VpssNode::process_frame(pool::MemBlock *block, FrameBuffer *src, FrameBuffer *dst)
{
  (void)block;

  if (!src || !dst)
    return false;

  // ---- 非变倍路径：保持原占位语义（pre 的像素级循环仍是占位实现，
  //      见 src/common/preprocess/README.md §6，所以这里不做处理直接放过）----
  if (!zoom_enabled_)
    return true;

  // ---- 1. 组 RGA 入参：源帧按 stride 描述，目标帧是整幅 ----
  const plat::RgaImage s = RgaImageOf(*src);
  const plat::RgaImage d = RgaImageOf(*dst);
  if (!s.valid() || !d.valid())
  {
    if (!warned_zoom_rga_fail_)
    {
      warned_zoom_rga_fail_ = true;
      std::cerr << "[" << get_full_name()
                << "] 电子变倍需要 dma-buf 帧（RGA 零拷贝），当前源/目标帧 fd="
                << src->fd() << "/" << dst->fd()
                << "，本帧跳过。堆内存模式（非 rk3588）请把 zoom.ratio 设回 1.0"
                << std::endl;
    }
    return false;
  }

  // ---- 2. 算 ROI（偶数对齐 + 夹紧都封在 ZoomRoi 里）----
  const plat::RgaRect roi =
      ZoomRoi(src->width, src->height, zoom_ratio_, zoom_cx_, zoom_cy_);
  if (roi.empty())
  {
    if (!warned_zoom_rga_fail_)
    {
      warned_zoom_rga_fail_ = true;
      std::cerr << "[" << get_full_name() << "] 变倍 ROI 非法（源 " << src->width
                << "x" << src->height << " ratio=" << zoom_ratio_
                << "），本帧跳过" << std::endl;
    }
    return false;
  }

  // ---- 3. 一条 blit：ROI → 整幅（缩放比 = 1:1/ratio）----
  if (!rga_->blit(s, roi, d, plat::RgaRect(0, 0, dst->width, dst->height)))
  {
    if (!warned_zoom_rga_fail_)
    {
      warned_zoom_rga_fail_ = true;
      std::cerr << "[" << get_full_name() << "] 变倍 blit 失败: "
                << rga_->last_error() << "（ROI=" << roi.x << "," << roi.y << " "
                << roi.w << "x" << roi.h << " → " << dst->width << "x"
                << dst->height << "，本帧丢弃；后续失败不再重复打印）" << std::endl;
    }
    return false;
  }

  ++zoom_frames_;
  if (zoom_frames_ == 1)
  {
    // 首帧把 ROI 打出来：对方"画面没变倍"时先看这行 —— ROI 是不是就等于整幅
    std::cout << "[" << get_full_name() << "] 变倍首帧: 源 " << src->width << "x"
              << src->height << " ROI=(" << roi.x << "," << roi.y << ") " << roi.w
              << "x" << roi.h << " → " << dst->width << "x" << dst->height
              << " ratio=" << zoom_ratio_ << std::endl;
  }

  // ---- 4. 叠加（配了 preprocess 才走；CPU 逐像素，失败不影响本帧有效性）----
  if (pre_opened_ && (!pre_cfg_.boxes.empty() || !pre_cfg_.texts.empty()))
  {
    const pre::PreStatus st = pre_.overlay_only(*dst);
    if (st != pre::PreStatus::OK && !warned_overlay_fail_)
    {
      warned_overlay_fail_ = true;
      std::cerr << "[" << get_full_name() << "] 变倍后叠加失败: "
                << pre::pre_status_str(st)
                << "（只影响叠加层，变倍后的画面照常推送）" << std::endl;
    }
  }

  return true;
}


