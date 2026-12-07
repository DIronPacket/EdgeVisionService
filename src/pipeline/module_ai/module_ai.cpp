#include "module_ai.h"

#include "ai_engine.h"      // 进程级单例（全工程唯一碰 rknn 的地方）
#include "block_profiler.h" // profile::get_profiler / now_us

#include <cstdio>
#include <cstdlib>
#include <cstring> // memset（画框只写 Y 平面，整行刷值）
#include <iostream>

namespace {

// 待上报队列上限：4 路 × 8 fps = 32 条/秒，主循环 200 ms 取一次 → 正常只有几条；
// 32 条足够覆盖「主循环被别的事拖住 1 秒」。再多说明通道没在发（没 broker /
// 未启用），此时丢**最旧**的并计数 —— 上报是「当前状态」，旧的不如新的。
const size_t kMaxPendingReports = 32;

// ------------------------------------------------------------------
// 配置取值小工具：缺字段 → 保持默认值（默认值定义在 ai_types.h）；
// 写了但类型 / 范围不对 → 整体拒绝（与 OsdNode 的口径一致：
// "未知字段忽略、已知字段错就拒"，不做"猜一个能跑的"）。
// ------------------------------------------------------------------
bool TakeBool(const json &o, const char *key, bool &v, const std::string &where,
              std::string &err) {
  if (!o.contains(key))
    return true;
  if (!o[key].is_boolean()) {
    err = where + "." + key + ": 必须是 bool";
    return false;
  }
  v = o[key].get<bool>();
  return true;
}

bool TakeInt(const json &o, const char *key, int lo, int hi, int &v,
             const std::string &where, std::string &err) {
  if (!o.contains(key))
    return true;
  if (!o[key].is_number_integer()) {
    err = where + "." + key + ": 必须是整数";
    return false;
  }
  const int got = o[key].get<int>();
  if (got < lo || got > hi) {
    char buf[200];
    std::snprintf(buf, sizeof(buf), ": 必须在 [%d, %d]（当前 %d）", lo, hi, got);
    err = where + "." + key + buf;
    return false;
  }
  v = got;
  return true;
}

bool TakeFloat(const json &o, const char *key, float lo, float hi, float &v,
               const std::string &where, std::string &err) {
  if (!o.contains(key))
    return true;
  if (!o[key].is_number()) {
    err = where + "." + key + ": 必须是数字";
    return false;
  }
  const float got = o[key].get<float>();
  if (got < lo || got > hi) {
    char buf[200];
    std::snprintf(buf, sizeof(buf), ": 必须在 [%.3f, %.3f]（当前 %.3f）", lo, hi, got);
    err = where + "." + key + buf;
    return false;
  }
  v = got;
  return true;
}

bool TakeString(const json &o, const char *key, std::string &v,
                const std::string &where, std::string &err) {
  if (!o.contains(key))
    return true;
  if (!o[key].is_string()) {
    err = where + "." + key + ": 必须是字符串";
    return false;
  }
  v = o[key].get<std::string>();
  return true;
}

// 颜色：既接受 "r,g,b"（DESIGN_AI §6.2 的写法），也接受 [r,g,b] 数组
bool ParseColor(const json &v, AiDrawCfg &draw, const std::string &where,
                std::string &err) {
  int rgb[3] = {0, 0, 0};
  if (v.is_string()) {
    const std::string s = v.get<std::string>();
    int idx = 0;
    size_t pos = 0;
    while (idx < 3) {
      const size_t comma = s.find(',', pos);
      const std::string part =
          (comma == std::string::npos) ? s.substr(pos) : s.substr(pos, comma - pos);
      if (part.empty()) {
        err = where + ": 颜色格式应为 \"r,g,b\"（当前 \"" + s + "\"）";
        return false;
      }
      rgb[idx++] = std::atoi(part.c_str());
      if (comma == std::string::npos)
        break;
      pos = comma + 1;
    }
    if (idx != 3) {
      err = where + ": 颜色格式应为 \"r,g,b\"（当前 \"" + s + "\"）";
      return false;
    }
  } else if (v.is_array() && v.size() == 3) {
    for (size_t i = 0; i < 3; ++i) {
      if (!v[i].is_number_integer()) {
        err = where + ": 颜色数组必须是 3 个整数（0~255）";
        return false;
      }
      rgb[i] = v[i].get<int>();
    }
  } else {
    err = where + ": 颜色写 \"r,g,b\" 或 [r,g,b]（0~255）";
    return false;
  }

  for (int i = 0; i < 3; ++i) {
    if (rgb[i] < 0 || rgb[i] > 255) {
      char buf[160];
      std::snprintf(buf, sizeof(buf), ": RGB 分量必须在 0~255（第 %d 个是 %d）", i + 1,
                    rgb[i]);
      err = where + buf;
      return false;
    }
  }
  draw.r = rgb[0];
  draw.g = rgb[1];
  draw.b = rgb[2];
  return true;
}

} // namespace

// ============================================================
// P4：抽帧调度（deadline 累加，纯函数）—— 修掉"实际 7.5 fps 而非 8"
// ============================================================
//
// 旧写法 `now - last_submit >= 0.9 * interval` 有两个毛病：
//   ① 每次提交都把"这次晚了多少"丢掉（last = now），30 fps 的 33.3 ms 栅格把 125 ms
//      量化成 133 ms，长期 7.5 fps；靠 10% 容差只能压到 7.5，压不回 8。
//   ② 容差是魔数：target_fps 一变（比如 10 fps → 100 ms），容差要重新猜。
// 改成 deadline 累加后：`next_due += interval` 不受"这次晚了多少"影响，长期无漂移；
//   单次间隔在 100 ms / 133 ms 之间跳，但 20 s 内严格 160 次（T11 模拟 + 实跑各一次）。
bool AiNode::ShouldSubmit(uint64_t now_us, uint64_t interval_us,
                          uint64_t *next_due_us) {
  if (next_due_us == NULL || interval_us == 0)
    return false; // interval=0 会让 deadline 永不前进（每帧都提交），直接关掉
  if (*next_due_us == 0) {
    *next_due_us = now_us + interval_us; // 首帧立即提交（不等一个周期）
    return true;
  }
  if (now_us < *next_due_us)
    return false;

  *next_due_us += interval_us;
  // 落后超过一个间隔（长时间没帧 / 引擎连续拒绝）→ 重新对齐到下一周期，
  //   **不补跑**：补跑会让 NPU 瞬间打满，队列也挡不住（深度 1 也只是全丢）。
  if (*next_due_us <= now_us)
    *next_due_us = now_us + interval_us;
  return true;
}

// ============================================================
// P3 ①：画框（M1）—— 只写 NV12 的 Y 平面，纯 CPU
// ============================================================
uint8_t AiNode::RgbToY(int r, int g, int b) {
  // BT.601 全范围（与 OsdParams 把 sRGB 转 NV12 用的是同一族系数）：
  //   Y = 0.299R + 0.587G + 0.114B
  // 纯绿 (0,255,0) → 149（(150×255+128)>>8）；纯红 77；纯白 255。
  if (r < 0) r = 0;
  if (r > 255) r = 255;
  if (g < 0) g = 0;
  if (g > 255) g = 255;
  if (b < 0) b = 0;
  if (b > 255) b = 255;
  const int y = (77 * r + 150 * g + 29 * b + 128) >> 8;
  return static_cast<uint8_t>(y < 0 ? 0 : (y > 255 ? 255 : y));
}

size_t AiNode::DrawBoxes(FrameBuffer &fb, const std::vector<DetBox> &boxes, int thickness,
                         uint8_t y_value) {
  // 只支持 NV12：Y 平面是 data[0]，行距 stride[0] 是**像素**（HANDOFF §1.7）。
  // 别的格式直接不画 —— 画不出来不影响视频，比"猜一个布局"安全。
  if (fb.fmt != PixelFormat::FMT_NV12 || fb.data[0] == NULL || fb.width <= 0 ||
      fb.height <= 0 || fb.stride[0] <= 0)
    return 0;

  int t = thickness;
  if (t < 1)
    t = 1;
  if (t > 20)
    t = 20;

  const int W = fb.width;
  const int H = fb.height;
  const size_t stride = static_cast<size_t>(fb.stride[0]);
  uint8_t *const y_plane = fb.data[0];
  size_t written = 0;

  for (size_t i = 0; i < boxes.size(); ++i) {
    const DetBox &b = boxes[i];
    if (b.w <= 0 || b.h <= 0)
      continue;

    int x0 = b.x;
    int y0 = b.y;
    int x1 = b.x + b.w - 1;
    int y1 = b.y + b.h - 1;
    if (x1 < 0 || y1 < 0 || x0 >= W || y0 >= H)
      continue; // 整框在帧外（模型偶尔给出边界外的框）
    if (x0 < 0)
      x0 = 0;
    if (y0 < 0)
      y0 = 0;
    if (x1 >= W)
      x1 = W - 1;
    if (y1 >= H)
      y1 = H - 1;

    const int w = x1 - x0 + 1;
    const int h = y1 - y0 + 1;
    // 线宽不许超过框的一半：否则四个边条互相盖住，小框会变成实心块
    int tk = t;
    if (tk > w / 2 && w / 2 > 0)
      tk = w / 2;
    if (tk > h / 2 && h / 2 > 0)
      tk = h / 2;
    if (tk < 1)
      tk = 1;

    // 上 / 下边：整行 memset（一行 = 框宽，几百字节，比逐像素快一个量级）
    for (int k = 0; k < tk; ++k) {
      std::memset(y_plane + static_cast<size_t>(y0 + k) * stride + x0, y_value, w);
      std::memset(y_plane + static_cast<size_t>(y1 - k) * stride + x0, y_value, w);
      written += static_cast<size_t>(w) * 2;
    }
    // 左 / 右边：每行只写 2×tk 个字节（跳过已被上下边覆盖的角）
    for (int y = y0 + tk; y <= y1 - tk; ++y) {
      uint8_t *row = y_plane + static_cast<size_t>(y) * stride;
      for (int k = 0; k < tk; ++k) {
        row[x0 + k] = y_value;
        row[x1 - k] = y_value;
      }
      written += static_cast<size_t>(tk) * 2;
    }
  }
  return written;
}

AiNode::AiNode() : running_(false) {
  // 预处理后端按平台创建（rk3588 → RGA；其余 → 空实现，ready() 恒 false）
  pre_.reset(plat::CreateRga());
}

AiNode::~AiNode() { stop(); }

void AiNode::create(int channel_id, const std::string &name) {
  channel_id_ = channel_id;
  m_name = name + std::to_string(channel_id);
  // 中间节点：消费上游传下来的块，与 VpssNode / OsdNode 一致用 USER 队列
  m_queue.InitQueue(m_name, 20, pool::QueueType::USER);
}

void AiNode::set_data(const char *config_str) {
  std::lock_guard<std::mutex> lock(cfg_mtx_);

  if (!config_str) {
    std::cerr << "[AiNode] Config string is null!" << std::endl;
    return;
  }

  AiConfig parsed;
  std::string err;
  if (!ParseConfig(std::string(config_str), parsed, err)) {
    last_error_ = err;
    // 配置错不拖死链路：保持默认值（enable=false）继续跑，错误留给启动日志
    std::cerr << "[AiNode] 配置无效: " << err << "（本节点保持关闭 = 纯透传）"
              << std::endl;
    return;
  }

  cfg_ = parsed;
  enable_ = parsed.enable;
  last_error_.clear();
  log_config(parsed);
}

void AiNode::log_config(const AiConfig &cfg) const {
  std::cout << "[AiNode] 配置已加载: enable=" << (cfg.enable ? "true" : "false")
            << " src_slot=" << cfg.src_slot
            << " model=" << (cfg.model.empty() ? "(空)" : cfg.model.c_str())
            << " input=" << cfg.input.width << "x" << cfg.input.height << "/"
            << cfg.input.fmt << (cfg.input.letterbox ? "/letterbox" : "/stretch")
            << " target_fps=" << cfg.target_fps
            << " conf=" << cfg.conf_threshold << " nms=" << cfg.nms_threshold
            << " max_det=" << cfg.max_det
            << " class_filter="
            << (cfg.class_filter.empty()
                    ? std::string("(全部)")
                    : std::to_string(cfg.class_filter.size()) + " 类")
            << " draw=" << (cfg.draw.enable ? "on" : "off") << "/"
            << cfg.draw.thickness << "px(" << cfg.draw.r << "," << cfg.draw.g << ","
            << cfg.draw.b << ")"
            << " report=" << (cfg.report.enable ? "on" : "off") << "/"
            << cfg.report.min_interval_ms << "ms"
            << (cfg.report.only_on_change ? "/only_change" : "/always")
            << " track=" << (cfg.track.enable ? "on" : "off");
  if (cfg.track.enable) {
    std::cout << "/iou" << cfg.track.iou_threshold << "/lost" << cfg.track.lost_ms
              << "ms/predict" << cfg.track.max_predict_ms << "ms/hits"
              << cfg.track.min_hits;
  }
  std::cout << std::endl;
}

bool AiNode::ParseConfig(const std::string &config_str, AiConfig &out,
                         std::string &err) {
  out = AiConfig();
  err.clear();

  if (config_str.empty()) {
    err = "配置为空";
    return false;
  }

  json j;
  try {
    j = json::parse(config_str);
  } catch (const std::exception &e) {
    err = std::string("JSON 语法错误: ") + e.what();
    return false;
  }

  if (!j.is_object()) {
    err = "顶层必须是 JSON 对象";
    return false;
  }
  // NodeConfigManager 会把节点配置包成 {"ai": {...}}（WrapAsSegment），
  // 所以这里只认这一层，避免和同一份配置里的别的段混在一起。
  if (!j.contains("ai")) {
    err = "配置中没有 ai 段（节点保持关闭 = 纯透传）";
    return false;
  }
  if (!j["ai"].is_object()) {
    err = "ai 段必须是对象";
    return false;
  }
  const json &p = j["ai"];

  AiConfig c;
  if (!TakeBool(p, "enable", c.enable, "ai", err))
    return false;
  if (!TakeString(p, "src_slot", c.src_slot, "ai", err))
    return false;
  if (c.src_slot.empty()) {
    err = "ai.src_slot: 不能为空";
    return false;
  }
  if (!TakeString(p, "model", c.model, "ai", err))
    return false;

  if (p.contains("input")) {
    if (!p["input"].is_object()) {
      err = "ai.input: 必须是对象";
      return false;
    }
    const json &in = p["input"];
    if (!TakeInt(in, "width", 64, 1280, c.input.width, "ai.input", err))
      return false;
    if (!TakeInt(in, "height", 64, 1280, c.input.height, "ai.input", err))
      return false;
    // YOLOv8 的最大 stride 是 32：输入尺寸不是 32 的倍数时，最后几层的
    // 特征图和 anchor 网格对不齐，框会系统性偏移（不是"精度略降"）。
    if ((c.input.width % 32) != 0 || (c.input.height % 32) != 0) {
      char buf[200];
      std::snprintf(buf, sizeof(buf),
                    ": 宽高必须是 32 的倍数（YOLOv8 stride=32，当前 %dx%d）",
                    c.input.width, c.input.height);
      err = "ai.input" + std::string(buf);
      return false;
    }
    if (!TakeString(in, "fmt", c.input.fmt, "ai.input", err))
      return false;
    if (c.input.fmt != "rgb888") {
      err = "ai.input.fmt: 目前只支持 rgb888（当前 \"" + c.input.fmt + "\"）";
      return false;
    }
    if (!TakeBool(in, "letterbox", c.input.letterbox, "ai.input", err))
      return false;
  }

  if (!TakeInt(p, "target_fps", 1, 120, c.target_fps, "ai", err))
    return false;
  if (!TakeFloat(p, "conf_threshold", 0.0f, 1.0f, c.conf_threshold, "ai", err))
    return false;
  if (!TakeFloat(p, "nms_threshold", 0.0f, 1.0f, c.nms_threshold, "ai", err))
    return false;
  if (!TakeInt(p, "max_det", 1, 300, c.max_det, "ai", err))
    return false;

  if (p.contains("class_filter")) {
    if (!p["class_filter"].is_array()) {
      err = "ai.class_filter: 必须是数组（空数组 = 不筛类别）";
      return false;
    }
    c.class_filter.clear();
    for (size_t i = 0; i < p["class_filter"].size(); ++i) {
      const json &e = p["class_filter"][i];
      if (!e.is_number_integer()) {
        err = "ai.class_filter[" + std::to_string(i) + "]: 必须是整数";
        return false;
      }
      const int cls = e.get<int>();
      if (cls < 0 || cls > 999) {
        err = "ai.class_filter[" + std::to_string(i) + "]: 必须是 0~999（当前 " +
              std::to_string(cls) + "）";
        return false;
      }
      c.class_filter.push_back(cls);
    }
  }

  if (p.contains("draw")) {
    if (!p["draw"].is_object()) {
      err = "ai.draw: 必须是对象";
      return false;
    }
    const json &d = p["draw"];
    if (!TakeBool(d, "enable", c.draw.enable, "ai.draw", err))
      return false;
    if (!TakeInt(d, "thickness", 1, 20, c.draw.thickness, "ai.draw", err))
      return false;
    if (d.contains("color") && !ParseColor(d["color"], c.draw, "ai.draw.color", err))
      return false;
  }

  if (p.contains("report")) {
    if (!p["report"].is_object()) {
      err = "ai.report: 必须是对象";
      return false;
    }
    const json &r = p["report"];
    if (!TakeBool(r, "enable", c.report.enable, "ai.report", err))
      return false;
    if (!TakeInt(r, "min_interval_ms", 0, 3600000, c.report.min_interval_ms,
                 "ai.report", err))
      return false;
    if (!TakeBool(r, "only_on_change", c.report.only_on_change, "ai.report", err))
      return false;
  }

  if (p.contains("track")) {
    if (!p["track"].is_object()) {
      err = "ai.track: 必须是对象";
      return false;
    }
    const json &t = p["track"];
    if (!TakeBool(t, "enable", c.track.enable, "ai.track", err))
      return false;
    if (!TakeFloat(t, "iou_threshold", 0.05f, 0.95f, c.track.iou_threshold,
                   "ai.track", err))
      return false;
    if (!TakeInt(t, "lost_ms", 50, 5000, c.track.lost_ms, "ai.track", err))
      return false;
    if (!TakeInt(t, "max_predict_ms", 0, 2000, c.track.max_predict_ms, "ai.track",
                 err))
      return false;
    if (!TakeInt(t, "min_hits", 1, 10, c.track.min_hits, "ai.track", err))
      return false;
    if (!TakeInt(t, "max_tracks", 1, 256, c.track.max_tracks, "ai.track", err))
      return false;
  }

  // 开了却没有模型路径 = 必然降级，属于配置错误，直接拒（比"跑起来才发现"便宜）
  if (c.enable && c.model.empty()) {
    err = "ai.model: enable=true 时必须给出 .rknn 路径";
    return false;
  }

  out = c;
  return true;
}

void AiNode::start() {
  if (running_.exchange(true))
    return;

  AiConfig cfg;
  {
    std::lock_guard<std::mutex> lock(cfg_mtx_);
    cfg = cfg_;
  }

  if (!enable_) {
    std::cout << "[" << get_full_name()
              << "] enable=false，本节点纯透传（零开销：不装载模型、不碰 NPU）"
              << std::endl;
  } else {
    // 抽帧参数在 start() 就算好（run() 每帧只做一次时间戳比较，不加锁）
    src_slot_ = cfg.src_slot;
    const int fps = cfg.target_fps > 0 ? cfg.target_fps : 8;
    submit_interval_us_ = static_cast<uint64_t>(1000000 / fps);
    next_due_us_ = 0; // 第一帧立刻提交

    // P3：画框 / 上报参数也只在这里取一次（run() 每帧不碰 cfg_、不加锁）
    draw_on_ = cfg.draw.enable;
    draw_thickness_ = cfg.draw.thickness;
    draw_y_ = RgbToY(cfg.draw.r, cfg.draw.g, cfg.draw.b);
    report_on_ = cfg.report.enable;
    report_interval_ms_ = static_cast<uint64_t>(cfg.report.min_interval_ms > 0
                                                    ? cfg.report.min_interval_ms
                                                    : 0);
    report_only_on_change_ = cfg.report.only_on_change;
    last_result_ts_ = 0;
    last_report_ms_ = 0;
    last_report_sig_.clear();

    // M2：跟踪补帧（默认关；开了之后画框坐标来自外推轨迹，不再等于检测坐标）
    track_on_ = cfg.track.enable;
    tracker_.SetCfg(cfg.track);
    if (track_on_) {
      std::cout << "[" << get_full_name() << "] 跟踪补帧: 开（iou>="
                << cfg.track.iou_threshold << " lost=" << cfg.track.lost_ms
                << "ms predict<=" << cfg.track.max_predict_ms
                << "ms min_hits=" << cfg.track.min_hits
                << " max=" << cfg.track.max_tracks << "）" << std::endl;
    }

    // 1. 预处理后端自检：RGA 可用 / 头库版本一致（platform/rga 子库，OSD 共用同一份）。
    //    注意：引擎内部也持有一个后端实例（推理线程用），这里这一份只用于启动
    //    日志 —— 让联调第一眼就能看出"RGA 到底通不通"。
    std::cout << "[" << get_full_name() << "] 预处理后端: " << pre_->backend()
              << std::endl;
    if (!pre_->ready())
      std::cerr << "[" << get_full_name() << "] 预处理不可用: " << pre_->last_error()
                << "（推理会逐帧失败并计入 rga_fail，视频不受影响）"
                << std::endl;

    // 2. 推理引擎：失败只降级为透传，不把链路拖死（DESIGN_AI §6.4）
    AiEngine &eng = AiEngine::instance();
    if (eng.init(cfg)) {
      active_ = true;
      std::cout << "[" << get_full_name() << "] AiEngine 就绪: " << eng.sdk_version()
                << "，模型 " << cfg.model << std::endl;
    } else {
      active_ = false;
      std::cerr << "[" << get_full_name() << "] AiEngine 初始化失败: "
                << eng.last_error() << "（本节点降级为纯透传，不影响上下游）"
                << std::endl;
    }
  }

  thread_ = std::thread(&AiNode::run, this);
  std::cout << "[" << get_full_name() << "] Ai Node Started." << std::endl;
}

void AiNode::stop() {
  if (!running_.exchange(false))
    return;

  // 队列阻塞由 getBlock(100ms) 超时兜底（与 VpssNode / PrintNode 同款）
  if (thread_.joinable())
    thread_.join();

  // 引擎是进程级单例：这里只减引用（多通道开 AI 时最后一个 stop 才真正 destroy）
  if (active_) {
    AiEngine::instance().deinit();
    active_ = false;
  }

  track_on_ = false;
  tracker_.Reset(); // 轨迹属于「上一次运行」，stop/start 之间不该延续

  std::cout << "[" << get_full_name() << "] Ai Node Stopped." << std::endl;
}

void AiNode::run() {
  while (running_.load()) {
    pool::MemBlock *block = m_queue.getBlock(100);
    if (!block)
      continue;

    // ---- 透传分支 -------------------------------------------------
    // 未启用 / 引擎没起来：零拷贝、零额外内存，帧一个字节都不动，
    // 行为与不接本节点完全一致（DESIGN_AI §6.4「失败降级」）。
    if (!active_) {
      if (enable_ && !warned_passthrough_) {
        warned_passthrough_ = true;
        std::cerr << "[" << get_full_name()
                  << "] 引擎未就绪，本节点全程透传（原因见上面的启动日志）"
                  << std::endl;
      }
      push_input_pipe(block);
      m_queue.release(block);
      continue;
    }

    ++frame_no_;

    // 耗时只统计本节点的叠加工作（不含下游等待，与 OsdNode 同口径）
    profile::NodeProfiler *profiler = profile::get_profiler(block);
    if (profiler)
      profiler->begin(m_name);

    // 源帧只查一次：抽帧提交、画框、上报的坐标系都要用它
    //   （块上没有 nv12 槽位时为 NULL —— 与 P2 一样按"只透传"处理）
    FrameBuffer *src =
        block->_memMeta ? block->_memMeta->data<FrameBuffer *>(src_slot_) : NULL;

    // ---- 1) 抽帧判断：纯时间戳比较（<1 μs，§5.4 的"主链增量"就靠这一步）----
    // ★ 用 deadline 累加（ShouldSubmit）而不是"上次提交 + 间隔"：帧栅格会量化提交时刻，
    //   `last = now` 把每次的量化误差都吃进去（30 fps 下 125 ms 落成 133 ms → 长期
    //   7.5 fps）；deadline 只让单次间隔抖动、长期严格等于 target_fps
    //   （P4 实测 20 s = 160 次，见 TESTLOG §5.71）。
    const uint64_t now_us = profile::now_us();
    bool handed = false;
    if (ShouldSubmit(now_us, submit_interval_us_, &next_due_us_)) {
      if (!src || src->fd() < 0 || src->fmt != PixelFormat::FMT_NV12) {
        // 没有源帧 / 不是硬件缓冲（fd<0 说明是 BindMemory 的外部视图）
        if (!warned_no_src_) {
          warned_no_src_ = true;
          std::cerr << "[" << get_full_name() << "] 块上没有可推理的 \""
                    << src_slot_ << "\" NV12 帧（fd="
                    << (src ? src->fd() : -1) << "），本节点只做透传" << std::endl;
        }
      } else {
        AiRequest req;
        req.ts_ms = src->timestamp_ms;
        req.src_fd = src->fd();
        req.src_w = src->width;
        req.src_h = src->height;
        req.src_stride = src->stride[0];
        // 池块的"保活 + 归还"凭据：submit 成功后由推理线程在 RGA 结束时还
        req.frame.handle = block;
        req.frame.user = &m_queue;
        req.frame.release = &AiNode::ReleaseBlock;

        AiEngine &eng = AiEngine::instance();
        if (eng.submit(channel_id_, req)) {
          handed = true; // ★ 所有权已转移：下面**不能**再 release 这个块
          // deadline 已在 ShouldSubmit() 里推进，这里不用再记时间
        } else if (!warned_submit_fail_) {
          // 拒绝通常是永久的（未就绪 / 已熔断）：不打断周期，按 target_fps 每拍重试一次
          //   （旧行为是每帧都试，30 fps 下白跑 4 次加锁；日志各自只打一条）
          warned_submit_fail_ = true;
          // 区分两种"拒绝"：熔断（连续失败/卡死 → 本进程不再推理）与未就绪
          std::cerr << "[" << get_full_name() << "] 引擎拒绝提交"
                    << (eng.degraded()
                            ? "（已熔断：连续失败或卡死，本进程转纯透传，重启才会重试）"
                            : "（未就绪/已停止）")
                    << "，本帧继续透传" << std::endl;
        }
      }
    }

    // ---- 2) 结果挂槽位：下游从 "ai" 槽位读（画框/上报本节点自己用最新结果）----
    std::shared_ptr<const AiResult> latest =
        AiEngine::instance().latest(channel_id_);
    if (latest && block->_memMeta) {
      // 槽位即所有权：new 出来的对象由 MemMeta 析构 / 同名覆盖时释放
      //   槽位名用 kAiResultSlot（ai_types.h）：OSD 的 ai 元素按同一个常量读，
      //   两边写死 "ai" 时只要有一处打错，运行期就是"静默画不出框"。
      block->_memMeta->set_ptr<AiResult *>(kAiResultSlot, new AiResult(*latest));
    }

    // 是否"新结果"：latest 是每路最新，同一份结果会跟着随后每一帧回来，
    //   必须按 ts 去重（跟踪只更新一次、上报只报一次，否则 1 次推理会被当成 30 次）。
    const bool fresh = (latest && latest->ts_ms != last_result_ts_);
    if (fresh) {
      last_result_ts_ = latest->ts_ms;
      // M2：新结果 → 更新轨迹（8 fps 才走这里；速度用真实帧时间差算）
      if (track_on_)
        tracker_.Update(latest->boxes, latest->ts_ms);
    }

    // ---- 3) 画框：track 开 = 用外推到**当前帧时间**的轨迹；否则用检测原框（P3）----
    //   当前帧时间取 src->timestamp_ms（采集时刻）而不是 now_us（处理时刻）：
    //   排队抖动几百 μs 会让外推距离偏，采集时刻没有这个问题。
    if (draw_on_ && src != NULL) {
      const uint64_t cur_ms = src->timestamp_ms;
      std::vector<DetBox> draw_boxes;
      if (latest)
        SelectDrawBoxes(latest->boxes, track_on_, tracker_, cur_ms, &draw_boxes);
      if (!draw_boxes.empty() &&
          DrawBoxes(*src, draw_boxes, draw_thickness_, draw_y_) > 0) {
        ++draw_frames_;
        // 其中"用外推轨迹画的"帧数：**补帧真的在工作的唯一日志证据**
        //   （draw 只说明画了框，可能是退回 raw 画的；两者一起看才分得清）
        if (track_on_ && tracker_.size() > 0)
          ++track_frames_;
      }
    }

    // ---- 4) 上报（P3）：只在"新结果"上判断一次 ----
    //   发的是**检测原框**（不是外推框）：上报语义是"这一刻检测到了什么"，
    //   外推坐标是给人看的补帧，报出去会让下游拿到猜出来的位置。
    if (report_on_ && fresh) {
      maybe_queue_report(*latest, src, now_us);
    }

    // ---- 5) 诊断行：每 40 帧一条（与引擎的 [ai] 统计行同节奏）----
    if ((draw_on_ || report_on_) && (frame_no_ % 40) == 0) {
      size_t queued = 0;
      size_t dropped = 0;
      size_t pending = 0;
      {
        std::lock_guard<std::mutex> lock(rep_mtx_);
        queued = rep_queued_;
        dropped = rep_dropped_;
        pending = rep_queue_.size();
      }
      std::cout << "[" << get_full_name() << "] draw=" << draw_frames_ << " 帧";
      if (track_on_)
        std::cout << "(轨迹 " << track_frames_ << ")";
      std::cout << " 上报入队=" << queued << " 条（丢弃 " << dropped << "，待发 "
                << pending << "）"
                << " 轨迹=" << tracker_.size() << std::endl;
    }

    if (profiler)
      profiler->end(m_name);

    // 中间节点：处理后交给下游，然后归还块
    push_input_pipe(block);
    if (!handed)
      m_queue.release(block);
  }
}

// ============================================================
// P3 ②：上报队列（节点线程 push，媒体主循环 drain → MQTT）
// ============================================================
void AiNode::maybe_queue_report(const AiResult &res, const FrameBuffer *src,
                                uint64_t now_us) {
  // 签名 = 框数量 + 每个框的类别（DESIGN_AI §6.2 的口径：**数量 / 类别**变化才算变）。
  //   为什么不把坐标算进签名：8 fps 下同一个人的框每帧都在抖 1~2 px，带坐标等于
  //   「每帧都变」，only_on_change 就退化成 always（还会被 min_interval 截成 1 条/秒）。
  //   要连续坐标就把 only_on_change 设成 false。
  std::string sig = std::to_string(res.boxes.size());
  for (size_t i = 0; i < res.boxes.size(); ++i) {
    sig += (i == 0) ? ':' : ',';
    sig += std::to_string(res.boxes[i].cls);
  }

  if (report_only_on_change_ && sig == last_report_sig_)
    return; // 场景没变（框数量与类别一致）→ 一条都不发

  const uint64_t now_ms = now_us / 1000;
  if (last_report_ms_ != 0 && now_ms - last_report_ms_ < report_interval_ms_)
    return; // 距上一条太近：min_interval 是**下限**，攒到下一次再报最新状态

  AiReport rep;
  rep.channel = channel_id_;
  // 分辨率取**当前帧**（boxes 的坐标系）。同一通道分辨率固定，所以这与结果帧
  // 自身的宽高是同一个值；真换了分辨率也不会报出"坐标与 w/h 不匹配"的组合。
  rep.width = (src != NULL) ? src->width : 0;
  rep.height = (src != NULL) ? src->height : 0;
  rep.ts_ms = res.ts_ms;
  rep.infer_ms = res.infer_ms;
  rep.dropped = res.dropped;
  rep.boxes = res.boxes;

  std::lock_guard<std::mutex> lock(rep_mtx_);
  if (rep_queue_.size() >= kMaxPendingReports) {
    rep_queue_.erase(rep_queue_.begin()); // 丢最旧：上报是「当前状态」，旧的不如新的
    ++rep_dropped_;
  }
  rep_queue_.push_back(rep);
  ++rep_queued_;

  last_report_ms_ = now_ms;
  last_report_sig_ = sig;
}

// ============================================================
// M2：画框选择 —— track 开 = 外推轨迹，关 = 检测原框（= P3 行为）
// ============================================================
void AiNode::SelectDrawBoxes(const std::vector<DetBox> &raw, bool track_on,
                             const TrackManager &tracker, uint64_t now_ms,
                             std::vector<DetBox> *out) {
  if (out == NULL)
    return;
  out->clear();
  if (!track_on) {
    *out = raw; // P3：画的坐标**就是**检测坐标（可追溯到某次推理）
    return;
  }
  // 一条轨迹都还没有（第一拍 / 刚 Reset）→ 用原框，否则首次检测会被丢掉一帧
  if (tracker.size() == 0) {
    *out = raw;
    return;
  }
  // 有轨迹就只画轨迹（含"这一拍检测为空、靠外推延续"的轨迹）：
  //   这里**不**退回 raw —— min_hits>1 时 raw 里有还没确认的单帧误检，
  //   退回 raw 等于把抑制逻辑绕过去了。
  tracker.Predict(now_ms, out);
}

size_t AiNode::track_count() const { return tracker_.size(); }

size_t AiNode::drain_reports(std::vector<AiReport> *out) {
  if (out == NULL)
    return 0;
  std::lock_guard<std::mutex> lock(rep_mtx_);
  const size_t n = rep_queue_.size();
  if (n == 0)
    return 0;
  out->insert(out->end(), rep_queue_.begin(), rep_queue_.end());
  rep_queue_.clear();
  return n;
}

size_t AiNode::reports_queued() const {
  std::lock_guard<std::mutex> lock(rep_mtx_);
  return rep_queued_;
}

size_t AiNode::reports_dropped() const {
  std::lock_guard<std::mutex> lock(rep_mtx_);
  return rep_dropped_;
}

void AiNode::ReleaseBlock(void *queue, void *block) {
  // 由推理线程在 RGA 完成后调用：把主链交给它的池块还回同一个队列
  // （名字即队列名，与 getBlock/pushBlock 的计数口径一致）
  if (!queue || !block)
    return;
  static_cast<pool::MemQueue *>(queue)->release(
      static_cast<pool::MemBlock *>(block));
}

bool AiNode::is_enabled() const { return enable_; }

AiConfig AiNode::config() const {
  std::lock_guard<std::mutex> lock(cfg_mtx_);
  return cfg_;
}

std::string AiNode::last_error() const {
  std::lock_guard<std::mutex> lock(cfg_mtx_);
  return last_error_;
}

const char *AiNode::pre_backend() const { return pre_ ? pre_->backend() : "cpu(no-rga)"; }
