#include "module_osd.h"

#include "block_profiler.h" // profile::get_profiler / NodeProfiler::begin/end
#include "frame_drawer.h"   // pre::FrameDrawer（像素原语的具体类型）
#include "osd_ai_draw.h"    // ai 元素（M2-2）：遍历检测框 + 标签排版（纯函数）

#include <cstdio>
#include <cstring>
#include <iostream>

using json = nlohmann::json;

namespace
{

  // PiP 走硬件的两个实测下限（S5 探针，TESTLOG §5.39 / docs/design/DESIGN_OSD.md §3.5）：
  //   kRgaMinRectWidth    —— rect 宽 < 68 时 imcrop 一律 IM_STATUS_FAILED（66/64 失败、
  //                           68 起成功；与 rect 高、与帧尺寸、与 stride 都无关）；
  //                           小于该宽度就直接走 CPU，免得每帧往驱动里塞一个必失败的 job。
  //   kPipBufStrideAlign  —— 中转缓冲的 stride 必须 16 对齐：stride=68（不 padding）
  //                           时 imcrop 失败，stride=80 + 逻辑宽 68 时成功且像素一致。
  const int kRgaMinRectWidth = 68;
  const int kPipBufStrideAlign = 16;

  // "ai" 元素等上游结果的宽限期（帧）：AI 引擎冷启动 + 首帧推理 ≈ 0.3~0.5 s，
  // 那期间块上还没有 "ai" 槽位是正常的。连续超过这个帧数（30 fps 下 ≈ 2 s）
  // 仍然没有，才判定"上游没接 AiNode / 接在 osd 之后"并告警一次。
  const unsigned long kAiMissWarnFrames = 60;

  // FrameBuffer → plat::RgaImage（平台层硬件 2D 的入参描述）。
  // ★ stride 语义换算：FrameBuffer::stride[0] 对 NV12/YUV420P 是**像素**步长，
  //   对 BGR888 是**字节**步长（stride_w*3，见 frame_buffer.h）；而
  //   plat::RgaImage::stride 一律是像素，所以三字节格式要除 3 再传。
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

} // namespace

// ==========================================
// 配置解析 + 校验（纯函数）
//
// 实现搬到了 osd_params.cpp —— 参数对象 OsdParams 的热更 / 回写都要用同一套校验，
// 分两个文件就会有两套口径（"改配置被拒但热更通过"这种不一致最坑）。
// 这里只留一个与 T9 约定的入口（入参是 {"osd": {...}} 形态的字符串）。
// ==========================================
bool OsdNode::ParseConfig(const std::string &config_str, OsdConfig &out,
                          std::string &err)
{
  return ParseOsdConfigString(config_str, out, err);
}

// ==========================================
// 生命周期（与 PrintNode / VpssNode / RecordNode 同款）
// ==========================================
OsdNode::OsdNode() : running_(false)
{
  // 硬件 2D 后端按平台创建（rk3588 → RGA；其余 → 空实现，ready() 恒 false）
  rga_.reset(plat::CreateRga());
}

OsdNode::~OsdNode() { stop(); }

void OsdNode::create(int channel_id, const std::string &name)
{
  channel_id_ = channel_id;
  m_name = name + std::to_string(channel_id);
  // 中间节点：消费上游传下来的块，与 Push/Vpss/Print/Record 一致用 USER 队列
  m_queue.InitQueue(m_name, 20, pool::QueueType::USER);
}

void OsdNode::set_data(const char *config_str)
{
  if (!config_str)
  {
    std::lock_guard<std::mutex> lock(cfg_mtx_);
    last_error_ = "配置字符串为空指针";
    std::cerr << "[OsdNode] 配置字符串为空指针，节点保持关闭（纯透传）" << std::endl;
    return;
  }

  // 参数对象接管一切：raw JSON + 编译快照 + 回写目标（见 osd_params.h）
  std::string err;
  if (!params_.Load(std::string(config_str), err))
  {
    // 校验失败：**不崩链路、不猜意图** —— 关掉本节点并按原样透传，
    // 把原因留给日志和 last_error()（诊断时一眼能看出是哪个字段）
    std::lock_guard<std::mutex> lock(cfg_mtx_);
    last_error_ = err;
    std::cerr << "[" << (m_name.empty() ? std::string("osd") : m_name)
              << "] 配置被拒，本节点透传：" << err << std::endl;
    return;
  }

  {
    std::lock_guard<std::mutex> lock(cfg_mtx_);
    last_error_.clear();
  }

  std::shared_ptr<const OsdConfig> cfg = params_.snapshot();
  if (!cfg)
    return;

  // 统计各类型数量：日志里一眼能核对"配置写了几项、实际生效几项"
  size_t n_text = 0, n_box = 0, n_cross = 0, n_track = 0, n_pip = 0, n_ai = 0;
  for (size_t i = 0; i < cfg->elements.size(); ++i)
  {
    if (!cfg->elements[i].enable)
      continue;
    switch (cfg->elements[i].type)
    {
    case OsdElementType::TEXT:
      ++n_text;
      break;
    case OsdElementType::BOX:
      ++n_box;
      break;
    case OsdElementType::CROSSHAIR:
      ++n_cross;
      break;
    case OsdElementType::TRACK:
      ++n_track;
      break;
    case OsdElementType::PIP:
      ++n_pip;
      break;
    case OsdElementType::AI:
      ++n_ai;
      break;
    }
  }
  const size_t active = n_text + n_box + n_cross + n_track + n_pip + n_ai;

  std::cout << "[OsdNode] 叠加配置已加载: enable=" << (cfg->enable ? "true" : "false")
            << " src_slot=" << cfg->src_slot << " 元素=" << active
            << "（text=" << n_text << " box=" << n_box << " crosshair=" << n_cross
            << " track=" << n_track << " pip=" << n_pip << " ai=" << n_ai << "）"
            << " font=" << (cfg->font.path.empty() ? std::string("<未配置>") : cfg->font.path)
            << " blend=" << cfg->engine.blend << std::endl;

  // AI 元素依赖上游节点往块上挂 "ai" 槽位：链路顺序写反（osd 在 ai 之前）时
  // 画面上不会有框，而配置看起来完全正常 —— 所以这里提前说一句，省得去翻代码。
  if (cfg->enable && n_ai > 0)
    std::cout << "[OsdNode] ai 元素: 从块上 \"" << kAiResultSlot
              << "\" 槽位读检测结果（要求上游接 AiNode 且在 osd 之前），"
                 "没有该槽位时本元素不画、其它元素照常"
              << std::endl;

  // 回写目标：只说一次，免得后面热更回写时有人以为写到了 node.json
  if (!params_.include_file().empty())
    std::cout << "[OsdNode] 参数回写目标: " << params_.include_file() << " ← "
              << (params_.include_key().empty() ? std::string("整个文件")
                                                : params_.include_key())
              << "（热更过的参数在 stop() 时自动写回）" << std::endl;

  if (cfg->enable && active == 0)
    std::cout << "[OsdNode] enable=true 但没有任何生效元素（elements 为空或全 "
                 "enable=false），本节点等价透传"
              << std::endl;

  // PiP 后端在配置加载期就报一次：排障时"PiP 到底走没走硬件"不必等日志刷帧
  if (cfg->enable && n_pip > 0)
  {
    std::cout << "[OsdNode] PiP 后端: " << rga_->backend()
              << (cfg->engine.rga_pip ? "（engine.rga_pip=true）"
                                      : "（engine.rga_pip=false，强制 CPU）")
              << "；帧无 dma-buf 或驱动报错时自动回退 CPU" << std::endl;
  }
}

void OsdNode::start()
{
  if (running_.exchange(true))
    return;

  std::shared_ptr<const OsdConfig> cfg = params_.snapshot();
  if (cfg && cfg->enable && cfg->active_count() > 0)
    open_font(cfg->font);
  else
    std::cout << "[" << get_full_name() << "] Osd Node 透传（"
              << ((cfg && cfg->enable) ? "无生效元素" : "enable=false") << "）"
              << std::endl;

  thread_ = std::thread(&OsdNode::run, this);
  std::cout << "[" << get_full_name() << "] Osd Node Started." << std::endl;
}

void OsdNode::stop()
{
  // 注意顺序：先停线程（绘制不再读参数），再回写参数 —— 否则可能把"写盘时的
  // 参数"和"最后一帧画的参数"错开，日志与实际文件不一致。
  if (running_.exchange(false))
  {
    // 队列阻塞由 getBlock(100ms) 超时兜底（与 PrintNode / VpssNode 同款）
    if (thread_.joinable())
      thread_.join();

    std::cout << "[" << get_full_name() << "] Osd Node Stopped." << std::endl;
  }

  // ---- 退出时把当前参数对象写回 config 里对应的那段 JSON ----
  // 只在"被热更改过"时才真写：没改过的不动文件（不重排格式、不动 mtime）。
  // 没起过线程也会走到这里（stop() 幂等，析构里还会再调一次）。
  if (!params_.dirty())
    return;

  std::string err;
  if (params_.Persist(err))
  {
    std::cout << "[" << get_full_name() << "] 参数已回写: " << params_.include_file()
              << " ← "
              << (params_.include_key().empty() ? std::string("整个文件")
                                                : params_.include_key())
              << "（原子替换：tmp + fsync + rename）" << std::endl;
  }
  else
  {
    std::cerr << "[" << get_full_name() << "] 参数回写失败（本次热更只在本进程内生效）: "
              << err << std::endl;
  }
}

// ==========================================
// 字体：先 ttf（FreeType），失败再退点阵字（.evsfont），都没有就跳过文字类元素
//
// 参数来自快照（不是成员）→ 热更 font 后才可能重开；重开由 maybe_reload_font 判断
// "真的变了"，避免每帧都去 load 一遍字体文件。
// ==========================================
void OsdNode::open_font(const OsdFontCfg &font)
{
  font_ready_ = false;
  font_applied_ = font;

  if (!font.path.empty())
  {
    if (text_renderer_.set_truetype_font(font.path, font.size))
    {
      font_ready_ = true;
      std::cout << "[" << get_full_name() << "] 字体: FreeType \"" << font.path
                << "\" 字号 " << font.size << "（行高 "
                << text_renderer_.font_height() << "）" << std::endl;
      return;
    }
    std::cerr << "[" << get_full_name() << "] 矢量字体加载失败: \"" << font.path
              << "\"（常见原因：路径不对 / 构建未开 BUILD_FREETYPE_OSD）"
              << std::endl;
  }

  if (!font.bitmap_path.empty())
  {
    if (text_renderer_.set_bitmap_font(font.bitmap_path))
    {
      font_ready_ = true;
      std::cout << "[" << get_full_name() << "] 字体: 点阵 \"" << font.bitmap_path
                << "\"（行高 " << text_renderer_.font_height() << "）" << std::endl;
      return;
    }
    std::cerr << "[" << get_full_name() << "] 点阵字体加载失败: \""
              << font.bitmap_path << "\"" << std::endl;
  }

  if (!warned_no_font_)
  {
    warned_no_font_ = true;
    std::cerr << "[" << get_full_name()
              << "] 没有可用字体：text / track 元素的文字部分会被跳过（框、十字、PiP "
                 "照常画）"
              << std::endl;
  }
}

void OsdNode::maybe_reload_font(const OsdConfig &cfg)
{
  if (cfg.font == font_applied_)
    return;
  // 只在真有文字类生效元素时才值得加载字体（纯框/十字/PiP 不需要）
  if (!cfg.enable || cfg.active_count() == 0)
  {
    font_applied_ = cfg.font;
    return;
  }
  std::cout << "[" << get_full_name() << "] 热更: 字体变了，重新加载"
            << "（size " << font_applied_.size << " → " << cfg.font.size << "）"
            << std::endl;
  warned_no_font_ = false; // 换字体后允许再告警一次
  open_font(cfg.font);
}

// ==========================================
// 主循环：拿块 → 取参数快照 → 画 → 推给下游 → 归还
//
// 快照（snapshot）是热更的关键：每帧开头取一次 shared_ptr，整帧都用这一份 ——
// 中途被别的线程热更也只影响下一帧，绝不会画出"改了一半"的画面。
// 取快照只是一次加锁 + 引用计数拷贝，量级 ~100 ns，相对 3~4 ms/帧的绘制可忽略。
// ==========================================
void OsdNode::run()
{
  while (running_.load())
  {
    pool::MemBlock *block = m_queue.getBlock(100);
    if (!block)
      continue;

    std::shared_ptr<const OsdConfig> cfg = params_.snapshot();

    // 透传路径：未启用 / 没有生效元素。零拷贝零分配，接进链路与不接完全一致。
    if (!cfg || !cfg->enable || cfg->active_count() == 0)
    {
      push_input_pipe(block);
      m_queue.release(block);
      continue;
    }

    // 热更改过 font 才重开字体（比较三个字段，代价可忽略）
    maybe_reload_font(*cfg);

    FrameBuffer *fb = block->_memMeta
                          ? block->_memMeta->data<FrameBuffer *>(cfg->src_slot)
                          : NULL;
    if (!fb)
    {
      if (!warned_no_src_)
      {
        warned_no_src_ = true;
        std::cerr << "[" << get_full_name() << "] 块上没有 \"" << cfg->src_slot
                  << "\" 槽位的帧（上游不是 ViNode/VpssNode，或 src_slot 配错），"
                     "本帧跳过"
                  << std::endl;
      }
      m_queue.release(block);
      continue;
    }

    // 耗时只统计本节点的叠加工作，不含下游等待
    profile::NodeProfiler *profiler = profile::get_profiler(block);
    if (profiler)
      profiler->begin(m_name);

    // ---- 本帧的检测结果（M2-2）----
    // 只在"配置里真有生效的 ai 元素"时才去查槽位：不配 ai 元素时连本次哈希
    // 查找都不做，保持"不接 AI = 与接本节点前完全一致"。
    // 槽位里放的是 `new AiResult(...)`（所有权随槽位），所以 data 拿到的是
    // AiResult*，本帧只读、不删 —— 不碰所有权是 OSD 的职责边界。
    const AiResult *ai = NULL;
    if (cfg->needs_ai() && block->_memMeta)
    {
      ai = block->_memMeta->data<AiResult *>(kAiResultSlot);
      if (ai)
      {
        ai_miss_ = 0;
      }
      else if (++ai_miss_ > kAiMissWarnFrames && !warned_no_ai_)
      {
        // 冷启动的头几百毫秒 AI 还没出第一个结果（引擎 init + 首帧推理 ≈ 0.3~0.5 s），
        // 那期间槽位当然是空的 —— 只有"连续 kAiMissWarnFrames 帧都没有"才说明
        // 上游真的没接 AiNode（或者接在了 osd 之后），此时告警才有意义。
        warned_no_ai_ = true;
        std::cerr << "[" << get_full_name() << "] 配置里有 ai 元素，但连续 "
                  << ai_miss_ << " 帧块上都没有 \"" << kAiResultSlot
                  << "\" 槽位（上游没接 AiNode 或接在 osd 之后）："
                     "该元素不画，其它元素照常（后续同样情况不再重复打印）"
                  << std::endl;
      }
    }

    const bool drawn = draw_frame(*fb, *cfg, ai);

    if (profiler)
      profiler->end(m_name);

    // 叠加失败不掐断视频：帧照常往下游走（视频断流的代价远大于少画几笔）
    (void)drawn;

    // AI 元素的产出节奏（每 300 帧 ≈ 10 s 一条）：
    //   "画了框"与"检测到目标"是两件事 —— AI 那侧有 `draw=N 帧` 日志，
    //   这里给的是 OSD 侧的数字，两个一对就能分清是哪一段没通。
    if (cfg->needs_ai() && ++frame_no_ % 300 == 0)
      std::cout << "[" << get_full_name() << "] ai 元素累计画框=" << ai_box_total_
                << " 个（已处理 " << frame_no_ << " 帧）" << std::endl;

    push_input_pipe(block);
    m_queue.release(block);
  }
}

// ==========================================
// 单帧入口：run() 每帧调它，T9 的 K 段也直接调它
//
// 为什么把「该不该画」和「画」合成一个函数：run() 里那条判断
// （"没启用 / 没有生效元素就纯透传"）正是 S4 接线最容易坏的地方 ——
// 判断写反或漏判，节点就会在 enable=false 时仍然改像素。把它放在
// 一个可被外部调用的入口里，测试就能直接断言「没启用时帧一个字节都不变」，
// 不用起线程、不用内存池。
//
// 热更后同一个帧缓冲的行为也一样：重新调一次 draw_once 就用新参数画（T9 M 段靠它断言）。
// ==========================================
bool OsdNode::draw_once(FrameBuffer &fb) { return draw_once(fb, NULL); }

bool OsdNode::draw_once(FrameBuffer &fb, const AiResult *ai)
{
  std::shared_ptr<const OsdConfig> cfg = params_.snapshot();
  if (!cfg || !cfg->enable || cfg->active_count() == 0)
    return false;
  maybe_reload_font(*cfg);
  return draw_frame(fb, *cfg, ai);
}

// ==========================================
// 在一帧上画完所有元素
//
// 逐帧路径的两条硬约束：不分配帧内存、不打日志（日志只允许"每种失败一次"）。
// 返回 false = 本帧一个元素都没画成（调用方不重试、不丢帧，只记一次日志）。
// ==========================================
bool OsdNode::draw_frame(FrameBuffer &fb, const OsdConfig &cfg, const AiResult *ai)
{
  if (fb.fmt != PixelFormat::FMT_NV12 || fb.width <= 0 || fb.height <= 0 ||
      (fb.height & 1) != 0 || (fb.width & 1) != 0 || !fb.data[0] || !fb.data[1])
  {
    if (!warned_bad_frame_)
    {
      warned_bad_frame_ = true;
      std::cerr << "[" << get_full_name() << "] 帧不可写（fmt="
                << static_cast<int>(fb.fmt) << " " << fb.width << "x" << fb.height
                << "）：叠加只支持宽高为偶数的 NV12，本帧跳过（后续同样情况不再重复打印）"
                << std::endl;
    }
    return false;
  }

  size_t drawn = 0;
  size_t skipped = 0;
  size_t no_ai = 0; // ai 元素本帧没有检测结果：正常情况，不算"画失败"
  for (size_t i = 0; i < cfg.elements.size(); ++i)
  {
    // enable=false 的元素保留在数组里（这样才能"再打开"），绘制时跳过
    if (!cfg.elements[i].enable)
    {
      ++skipped;
      continue;
    }
    // ai 元素在没有检测结果时**不是失败**：链路里没人往 "ai" 槽位挂结果
    //   （上游没接 AiNode），或者这一刻画面里真没有目标，两种都属正常。
    //   提前 continue 而不是让它返回 false，是为了不触发下面的"一个都没画成"
    //   告警 —— 否则只配了一个 ai 元素的节点会每帧误报一次。
    if (cfg.elements[i].type == OsdElementType::AI && (!ai || ai->boxes.empty()))
    {
      ++no_ai;
      continue;
    }
    if (draw_element(fb, cfg, cfg.elements[i], ai))
      ++drawn;
  }

  if (drawn == 0 && !warned_no_draw_)
  {
    const size_t attempted = cfg.elements.size() - skipped - no_ai;
    if (attempted > 0)
    {
      warned_no_draw_ = true;
      std::cerr << "[" << get_full_name() << "] 本帧 " << attempted
                << " 个生效元素一个都没画成（缺字体 / 元素全在帧外 / PiP 源越界），"
                   "原因见上面各元素的告警"
                << std::endl;
    }
  }

  return drawn > 0;
}

// ==========================================
// 单个元素分发到 S2 的像素原语
//
// 本函数只做"配置 → pre:: 结构体"的翻译，不自己写 YUV 循环：
// 否则会出现第二套绘图代码，两边裁剪 / 色度口径必然漂移。
// ==========================================
bool OsdNode::draw_element(FrameBuffer &fb, const OsdConfig &cfg, const OsdElement &e,
                           const AiResult *ai)
{
  switch (e.type)
  {
  case OsdElementType::TEXT:
    // 文本的 (x,y) 就是块左上角，交给 OsdRenderer（内含 UTF-8 解码 / 换行 / 测量）
    return draw_text_element(fb, e, e.rect.x, e.rect.y, e.text);

  case OsdElementType::BOX:
  {
    pre::BoxStyle bs;
    bs.rect = e.rect;
    bs.color = e.color;
    bs.thickness = e.thickness;
    bs.filled = e.filled;
    bs.alpha = e.alpha;
    return drawer_.draw_box(fb, bs) == pre::PreStatus::OK;
  }

  case OsdElementType::CROSSHAIR:
  {
    // 十字 = 横条 + 竖条两条实心细矩形，走 draw_box 而不是自己写循环：
    // 裁剪、色度写入、半透明混合都在 S2 里验过（T9 J1~J7b 共 47 项），
    // 这里再写一遍只会引入第三份口径。
    // (x,y) 是中心：横条高 thickness、宽 2*size+1；竖条对称。
    const int cx = e.rect.x;
    const int cy = e.rect.y;
    const int half = e.size;
    const int t = (e.thickness > 0) ? e.thickness : 1;

    pre::BoxStyle hbar;
    hbar.rect = pre::Rect(cx - half, cy - t / 2, half * 2 + 1, t);
    hbar.color = e.color;
    hbar.filled = true;
    hbar.alpha = e.alpha;

    pre::BoxStyle vbar;
    vbar.rect = pre::Rect(cx - t / 2, cy - half, t, half * 2 + 1);
    vbar.color = e.color;
    vbar.filled = true;
    vbar.alpha = e.alpha;

    const bool ok_h = drawer_.draw_box(fb, hbar) == pre::PreStatus::OK;
    const bool ok_v = drawer_.draw_box(fb, vbar) == pre::PreStatus::OK;
    return ok_h || ok_v;
  }

  case OsdElementType::TRACK:
  {
    pre::BoxStyle bs;
    bs.rect = e.rect;
    bs.color = e.color;
    bs.thickness = e.thickness;
    bs.filled = e.filled;
    bs.alpha = e.alpha;
    bool drawn = drawer_.draw_box(fb, bs) == pre::PreStatus::OK;

    // 标签默认放框外上方；上方不够高（贴边目标）就挪到框内顶部，
    // 否则标签会跑到屏幕外，看上去"只有框没有类名"。
    if (!e.text.empty())
    {
      const int lh = (text_renderer_.is_ready() ? text_renderer_.font_height() : 0) * e.scale;
      const int above = e.rect.y - lh - e.padding;
      const int label_y = (above >= 0) ? above : (e.rect.y + e.padding);
      if (draw_text_element(fb, e, e.rect.x, label_y, e.text))
        drawn = true;
    }
    return drawn;
  }

  case OsdElementType::PIP:
    return draw_pip(fb, cfg, e);

  case OsdElementType::AI:
  {
    // 框从哪来：块上的 "ai" 槽位（AiNode 每帧挂的 latest 结果）。
    //   ai == NULL 的两种情况都**不是错误**：上游没接 AiNode（链路里没有该节点），
    //   或者这一帧 AI 还没出结果（刚启动 / 模型加载失败降级）。两者都只是"本元素
    //   本帧没东西可画"，由 draw_frame 统一按"没画成"处理。
    if (!ai || ai->boxes.empty())
      return false;

    OsdAiStyle st;
    st.color = e.color;
    st.alpha = e.alpha;
    st.thickness = e.thickness;
    st.filled = e.filled;
    st.label_mode = e.label_mode;
    st.max_labels = e.max_labels;
    st.scale = e.scale;
    st.draw_bg = e.draw_bg;
    st.bg_color = e.bg_color;
    st.bg_alpha = e.bg_alpha;
    st.padding = e.padding;

    const int n = OsdAiDraw(fb, *ai, st, drawer_, text_renderer_);
    ai_box_total_ += static_cast<unsigned long>(n > 0 ? n : 0);
    return n > 0;
  }
  }

  return false;
}

// ==========================================
// 文本类元素（TEXT / TRACK 标签）
//
// 字体不可用是**正常分支**（默认构建不带 FreeType、也没放 .evsfont）：
// 告警一次后跳过文字，框 / 十字 / PiP 照常画，整帧不因此失败。
// ==========================================
bool OsdNode::draw_text_element(FrameBuffer &fb, const OsdElement &e, int x, int y,
                                const std::string &text)
{
  if (text.empty())
    return false;

  if (!text_renderer_.is_ready())
  {
    if (!warned_no_font_)
    {
      warned_no_font_ = true;
      std::cerr << "[" << get_full_name()
                << "] 没有可用字体：text / track 的文字部分被跳过（框、十字、PiP 照常画）。"
                   "要显示文字有两种办法：① -DBUILD_FREETYPE_OSD=ON 重新 configure 并配 "
                   "font.path 指 ttf/otf；② 给 font.bitmap_path 指一个 .evsfont 点阵字库"
                << std::endl;
    }
    return false;
  }

  pre::TextStyle st;
  st.color = e.color;
  st.alpha = e.alpha;
  st.scale = e.scale;
  st.bg_color = e.bg_color;
  st.bg_alpha = e.bg_alpha;
  st.bg_padding = e.padding;
  st.draw_bg = e.draw_bg;

  // bg=true 走 draw_banner：整行一条底条（逐字铺块会在字距处露出竖缝）
  const pre::PreStatus s = e.draw_bg
                               ? text_renderer_.draw_banner(fb, text, x, y, st)
                               : text_renderer_.draw_text(fb, text, x, y, st);
  if (s != pre::PreStatus::OK && !warned_text_fail_)
  {
    warned_text_fail_ = true;
    std::cerr << "[" << get_full_name() << "] 文字绘制失败（" << pre::pre_status_str(s)
              << "）：后续文字错误不再重复打印" << std::endl;
  }
  return s == pre::PreStatus::OK;
}

// ==========================================
// PiP：帧内 1:1 搬移（RGA 两段式；多条条件任一不满足就回退 CPU）
//
// 两段式的由来（S5 探针实测，TESTLOG §5.39 —— 纠正了 S0 时的理解）：
//   `imcrop(src, dst, rect)` 的 rect **只约束源**，图像永远落到 dst 的 (0,0)；
//   PiP 要 src(sx,sy) → dst(dx,dy)，两个偏移不同，光靠 imcrop 表达不了：
//     第一段 crop_to_origin : imcrop(frame → pip_buf)，把源框裁到中转缓冲原点
//     第二段 paste_from_origin: improcess(pip_buf → frame)，srect / drect 各自独立
//   中转缓冲顺带解决"源与目标在同一帧里重叠"的自我覆盖（CPU 路径也要它）。
//
// 什么时候走 CPU（每条都是"宁可慢，也别画错或写坏内存"）：
//   ① engine.rga_pip=false —— 配置显式关掉
//   ② fb.fd() < 0 —— 帧不是 DMA 缓冲（堆模式构建、T9 里 BindMemory 的视图）
//   ③ RGA 不可用（构建没开 / imcheckHeader 头库版本不符）或本帧两段式返回非 OK
//   ④ 目标框没有整体落在帧内 —— RGA 不做裁剪，越界会写到别的内存上
//   ⑤ 框宽 < kRgaMinRectWidth（68）—— 驱动这条路径在窄框上一律 EIO（实测边界）
//
// 4:2:0 约束（与 BUG_CASES §2.22 同一个坑）：UV 由 2x2 像素共享，所以源/目标坐标
// 一律向下对齐到偶数、宽高按偶数截断 —— 否则读到相邻单元的 UV，画面上出现
// "横向错半格"的彩边。
// ==========================================
bool OsdNode::draw_pip(FrameBuffer &fb, const OsdConfig &cfg, const OsdElement &e)
{
  if (e.src_rect.empty() || e.dst_rect.empty())
    return false;

  const int w = e.src_rect.w & ~1;
  const int h = e.src_rect.h & ~1;
  if (w <= 0 || h <= 0)
    return false;

  const int sx = e.src_rect.x & ~1;
  const int sy = e.src_rect.y & ~1;
  const int dx = e.dst_rect.x & ~1;
  const int dy = e.dst_rect.y & ~1;

  // 源必须完整落在帧内：源越界会让 UV 行读到下一行数据（画面上是横条彩纹）
  if (sx < 0 || sy < 0 || sx + w > fb.width || sy + h > fb.height)
  {
    if (!warned_pip_src_)
    {
      warned_pip_src_ = true;
      std::cerr << "[" << get_full_name() << "] pip 源区域 " << sx << "," << sy << " " << w
                << "x" << h << " 超出帧 " << fb.width << "x" << fb.height
                << "，该元素跳过（源不做裁剪，避免半块 UV 错位）" << std::endl;
    }
    return false;
  }

  // 目标裁剪到帧内（可见区），再按 2x2 单元遍历（CPU 路径）
  const int vx0 = (dx < 0) ? 0 : dx;
  const int vy0 = (dy < 0) ? 0 : dy;
  const int vx1 = (dx + w > fb.width) ? (fb.width & ~1) : (dx + w);
  const int vy1 = (dy + h > fb.height) ? (fb.height & ~1) : (dy + h);
  if (vx1 - vx0 <= 0 || vy1 - vy0 <= 0)
    return false;

  bool painted = false;

  // ---- 硬件路径（S5）：帧与中转缓冲都必须有 dma-buf fd，且目标框整体在帧内 ----
  if (cfg.engine.rga_pip && fb.fd() >= 0 && rga_ && rga_->ready() &&
      w >= kRgaMinRectWidth && dx >= 0 && dy >= 0 && dx + w <= fb.width &&
      dy + h <= fb.height && ensure_pip_buf(w, h))
  {
    // 两段式（语义见 src/platform/rga/README.md）：
    //   ① crop_to_origin：源框 → 中转缓冲原点（imcrop，rect 只约束源）
    //   ② blit          ：中转缓冲原点 → 帧内目标框（improcess，srect/drect 独立）
    // 不这么拆的话"源偏移"与"目标偏移"无法同时表达，而且"先拷到中转"顺带解决
    // 源/目标在同一帧里重叠时的自我覆盖。
    const plat::RgaImage src_img = RgaImageOf(fb);
    const plat::RgaImage mid_img = RgaImageOf(pip_buf_);
    const bool ok_crop =
        rga_->crop_to_origin(src_img, plat::RgaRect(sx, sy, w, h), mid_img);
    const bool ok_paste = ok_crop && rga_->blit(mid_img, plat::RgaRect(0, 0, w, h), src_img,
                                                plat::RgaRect(dx, dy, w, h));
    if (ok_crop && ok_paste)
    {
      ++pip_rga_count_;
      painted = true;
    }
    else
    {
      ++pip_fallback_count_;
      if (!warned_pip_rga_fail_)
      {
        warned_pip_rga_fail_ = true;
        // 只告警一次：驱动持续报错时逐帧打印会把日志刷满
        std::cerr << "[" << get_full_name() << "] PiP 的 RGA 两段式失败（" << rga_->last_error()
                  << "），本帧及后续失败帧回退 CPU 搬移" << std::endl;
      }
    }
  }

  // ---- CPU 路径 / 回退路径 ----
  if (!painted)
  {
    ++pip_cpu_count_;
    pip_copy_cpu(fb, sx, sy, w, h, dx, dy, vx0, vy0, vx1, vy1);
  }

  // 可选边框：贴 dst 外沿画空心框（半透明也支持，走 S2 的混合路径；
  // 边框永远 CPU —— RGA 的填充在本板 EIO，见 DESIGN_OSD §2.2）
  if (e.border_thickness > 0)
  {
    pre::BoxStyle bs;
    bs.rect = pre::Rect(dx, dy, w, h);
    bs.color = e.border_color;
    bs.thickness = e.border_thickness;
    bs.filled = false;
    bs.alpha = e.alpha;
    drawer_.draw_box(fb, bs);
  }

  return true;
}

// ==========================================
// PiP 的 CPU 搬移（S4 的实现，S5 起作为兜底）
//
// 先整块拷到中间缓冲：源与目标在同一帧里可能重叠，直接逐行搬会自我覆盖
// （scratch 跨帧复用，不参与帧内存池，也不在稳态路径上分配）。
// ==========================================
bool OsdNode::pip_copy_cpu(FrameBuffer &fb, int sx, int sy, int w, int h, int dx, int dy, int vx0,
                           int vy0, int vx1, int vy1)
{
  const size_t y_bytes = static_cast<size_t>(w) * static_cast<size_t>(h);
  const size_t uv_bytes = static_cast<size_t>(w) * static_cast<size_t>(h / 2);
  pip_scratch_.resize(y_bytes + uv_bytes);
  uint8_t *y_buf = pip_scratch_.data();
  uint8_t *uv_buf = y_buf + y_bytes;

  for (int r = 0; r < h; ++r)
  {
    std::memcpy(y_buf + static_cast<size_t>(r) * static_cast<size_t>(w),
                fb.data[0] + static_cast<size_t>(sy + r) * fb.stride[0] + sx,
                static_cast<size_t>(w));
  }
  for (int r = 0; r < h / 2; ++r)
  {
    // NV12：一行 UV 覆盖整行像素（w 个像素 = w/2 对 U/V，交错占 w 字节）
    std::memcpy(uv_buf + static_cast<size_t>(r) * static_cast<size_t>(w),
                fb.data[1] + static_cast<size_t>(sy / 2 + r) * fb.stride[1] + sx,
                static_cast<size_t>(w));
  }

  const int s_col0 = (vx0 - dx) & ~1;
  const int s_col1 = vx1 - dx;
  const int s_row0 = (vy0 - dy) & ~1;
  const int s_row1 = vy1 - dy;

  for (int r = s_row0; r < s_row1; ++r)
  {
    const int drow = dy + r;
    if (drow < 0 || drow >= fb.height)
      continue;
    std::memcpy(fb.data[0] + static_cast<size_t>(drow) * fb.stride[0] + (dx + s_col0),
                y_buf + static_cast<size_t>(r) * static_cast<size_t>(w) + s_col0,
                static_cast<size_t>(s_col1 - s_col0));
  }
  for (int r = s_row0 / 2; r * 2 < s_row1; ++r)
  {
    const int drow = dy / 2 + r;
    if (drow < 0 || drow >= fb.height / 2)
      continue;
    std::memcpy(fb.data[1] + static_cast<size_t>(drow) * fb.stride[1] + (dx + s_col0),
                uv_buf + static_cast<size_t>(r) * static_cast<size_t>(w) + s_col0,
                static_cast<size_t>(s_col1 - s_col0));
  }

  return true;
}

// ==========================================
// PiP 中转缓冲：w×h 的 NV12 DRM 缓冲（尺寸变化才重分配）
//
// 为什么用 FrameBuffer 而不是 new[]：RGA 走 dma-buf（wrapbuffer_fd），只有池块
// （rk3588 = MPP DRM）才有 fd；堆内存拿不到 fd，只能走 CPU 路径。
//
// 为什么 align 必须 16（S5 探针实测，TESTLOG §5.39）：stride = w 的 68 宽缓冲
// 交给 imcrop 直接失败；同一块像素改成 stride 80（逻辑宽仍报 68）就成功且逐像素
// 一致。所以分配时按 16 对齐 stride，wrapbuffer 时把 stride 单独传进去（见
// draw_pip 里 pip_buf_.stride[0]），逻辑宽高保持用户配置的值。
// ==========================================
bool OsdNode::ensure_pip_buf(int w, int h)
{
  if (pip_buf_.width == w && pip_buf_.height == h && pip_buf_.fd() >= 0)
    return true;

  pip_buf_.Release();
  if (!pip_buf_.Allocate(w, h, PixelFormat::FMT_NV12, kPipBufStrideAlign) ||
      pip_buf_.fd() < 0)
  {
    pip_buf_.Release();
    if (!warned_pip_buf_)
    {
      warned_pip_buf_ = true;
      std::cerr << "[" << get_full_name() << "] PiP 中转缓冲分配失败（" << w << "x" << h
                << " 的 DRM 缓冲拿不到）—— PiP 回退 CPU 搬移" << std::endl;
    }
    return false;
  }
  return true;
}

// ==========================================
// PiP 后端统计 / 后端名（T9 与排障用）
//
// 读写都在同一线程：run() 线程逐帧累加，测试直接调 draw_once() 后在同线程读。
// 跨线程读需要调用方自己同步（与 OsdNode 的整体假设一致：一节点一线程）。
// ==========================================
OsdNode::PipStats OsdNode::pip_stats() const
{
  PipStats s;
  s.cpu = pip_cpu_count_;
  s.rga = pip_rga_count_;
  s.fallback = pip_fallback_count_;
  return s;
}

const char *OsdNode::pip_backend() const { return rga_ ? rga_->backend() : "cpu(no-rga)"; }

// ==========================================
// 只读访问（T9 验收 / 诊断用）
// ==========================================
bool OsdNode::is_enabled() const
{
  std::shared_ptr<const OsdConfig> cfg = params_.snapshot();
  return cfg ? cfg->enable : false;
}

size_t OsdNode::element_count() const
{
  std::shared_ptr<const OsdConfig> cfg = params_.snapshot();
  return cfg ? cfg->active_count() : 0;
}

std::string OsdNode::last_error() const
{
  std::lock_guard<std::mutex> lock(cfg_mtx_);
  return last_error_;
}

OsdConfig OsdNode::config() const
{
  std::shared_ptr<const OsdConfig> cfg = params_.snapshot();
  return cfg ? *cfg : OsdConfig();
}

// ==========================================
// 运行期热更（线程安全）
//
// 每个 entry 都是「调参数对象 → 成功就打印一行 → 清掉字体/告警缓存里过期的部分」。
// 不在热更里做的事：重建链路、重新 set_data、改像素 —— 下一个取到快照的帧自然生效。
// ==========================================
void OsdNode::log_hot_update(const std::string &what)
{
  std::shared_ptr<const OsdConfig> cfg = params_.snapshot();
  if (!cfg)
    return;
  std::cout << "[" << get_full_name() << "] 热更: " << what << " → enable="
            << (cfg->enable ? "true" : "false") << " 生效元素=" << cfg->active_count()
            << "/" << cfg->elements.size()
            << (params_.dirty() ? "（下一帧生效，退出时回写）" : "") << std::endl;
}

bool OsdNode::hot_set_enabled(bool on, std::string *err)
{
  std::string e;
  const bool ok = params_.SetEnabled(on, e);
  if (ok)
  {
    log_hot_update(on ? "打开 OSD" : "关闭 OSD（纯透传）");
    return true;
  }
  {
    std::lock_guard<std::mutex> lock(cfg_mtx_);
    last_error_ = e;
  }
  std::cerr << "[" << get_full_name() << "] 热更被拒: " << e << std::endl;
  if (err)
    *err = e;
  return false;
}

bool OsdNode::hot_set_element_enabled(const std::string &selector, bool on,
                                      std::string *err)
{
  std::string e;
  const bool ok = params_.SetElementEnabled(selector, on, e);
  if (ok)
  {
    log_hot_update(std::string("元素 \"") + selector + (on ? "\" 打开" : "\" 关闭"));
    return true;
  }
  {
    std::lock_guard<std::mutex> lock(cfg_mtx_);
    last_error_ = e;
  }
  std::cerr << "[" << get_full_name() << "] 热更被拒: " << e << std::endl;
  if (err)
    *err = e;
  return false;
}

bool OsdNode::hot_set_element_color(const std::string &selector, const std::string &rgb,
                                    std::string *err, const std::string &field)
{
  std::string e;
  const bool ok = params_.SetElementColor(selector, rgb, e, field);
  if (ok)
  {
    log_hot_update("元素 \"" + selector + "\" 的 " + field + " → " + rgb);
    return true;
  }
  {
    std::lock_guard<std::mutex> lock(cfg_mtx_);
    last_error_ = e;
  }
  std::cerr << "[" << get_full_name() << "] 热更被拒: " << e << std::endl;
  if (err)
    *err = e;
  return false;
}

bool OsdNode::hot_apply_patch(const std::string &patch_json, std::string *err)
{
  std::string e;
  const bool ok = params_.ApplyPatch(patch_json, e);
  if (ok)
  {
    log_hot_update("patch " + patch_json);
    return true;
  }
  {
    std::lock_guard<std::mutex> lock(cfg_mtx_);
    last_error_ = e;
  }
  std::cerr << "[" << get_full_name() << "] 热更被拒: " << e << std::endl;
  if (err)
    *err = e;
  return false;
}

std::string OsdNode::hot_dump() const { return params_.Dump(); }

bool OsdNode::hot_dirty() const { return params_.dirty(); }

std::string OsdNode::hot_include_file() const { return params_.include_file(); }

std::string OsdNode::hot_include_key() const { return params_.include_key(); }

bool OsdNode::hot_save_now(std::string *err)
{
  std::string e;
  if (params_.Persist(e))
    return true;
  {
    std::lock_guard<std::mutex> lock(cfg_mtx_);
    last_error_ = e;
  }
  if (err)
    *err = e;
  return false;
}
