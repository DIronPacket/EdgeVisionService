#include "module_record.h"

#include "MemPool.h"
#include "block_profiler.h"

#include <algorithm>
#include <cerrno>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fcntl.h>
#include <iostream>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include <vector>

namespace
{

// 前缀/后缀判断的实现在下面（ListRecordings 附近），工具函数先用先声明
bool EndsWith(const std::string &s, const std::string &suffix);

// 目录 / 磁盘检查失败后的退避时间。nv12 是逐帧尝试开新段，不节流就会变成
// 「每帧一次 statvfs + opendir + 一行错误日志」（1080p30 = 30 次/秒、日志刷屏
// 把真正有用的信息压掉）。失败后 5 秒内直接跳过，不再重复检查。
const int64_t kIoRetryMs = 5000;

// 配置字符串统一转小写，容忍 FMP4 / fMP4 / Es / NV12 等写法
std::string Lower(const std::string &s)
{
  std::string r(s);
  for (size_t i = 0; i < r.size(); ++i)
    r[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(r[i])));
  return r;
}

const char *FormatName(RecordNode::Format f)
{
  switch (f)
  {
  case RecordNode::Format::ES:
    return "es";
  case RecordNode::Format::NV12:
    return "nv12";
  default:
    return "fmp4";
  }
}

// fmp4（默认）| es（别名 raw / annexb / bitstream）| nv12（别名 yuv / rawvideo）
// 非法值只告警并保留原值，不静默改语义（与 segment_seconds 的兜底口径一致）。
RecordNode::Format ParseFormat(const std::string &v, RecordNode::Format fallback)
{
  const std::string s = Lower(v);
  if (s == "fmp4" || s == "mp4")
    return RecordNode::Format::FMP4;
  if (s == "es" || s == "raw" || s == "annexb" || s == "bitstream")
    return RecordNode::Format::ES;
  if (s == "nv12" || s == "yuv" || s == "rawvideo")
    return RecordNode::Format::NV12;
  std::cerr << "[RecordNode] format 取值非法: " << v << "（只认 fmp4 / es / nv12），"
            << "保留 " << FormatName(fallback) << std::endl;
  return fallback;
}

// 录像文件的全部后缀（三种 format）。保留 / 磁盘水位按这些后缀一起清理：
// 换 format 之后，旧格式留下的文件也会照常被 max_files / retention_days 收掉。
bool IsRecordingName(const std::string &name)
{
  static const char *kExts[] = {".mp4", ".h264", ".h265", ".nv12"};
  for (size_t i = 0; i < sizeof(kExts) / sizeof(kExts[0]); ++i)
  {
    if (EndsWith(name, kExts[i]))
      return true;
  }
  return false;
}

// 删一个分段；nv12 的元数据是旁挂 .json，一起删，避免留下孤儿文件
void RemoveRecording(const std::string &path)
{
  ::unlink(path.c_str());
  if (EndsWith(path, ".nv12"))
    ::unlink((path + ".json").c_str());
}

// 写满 len 字节（write 可能短写 / 被信号打断）
bool WriteAll(int fd, const void *data, size_t len)
{
  const uint8_t *p = static_cast<const uint8_t *>(data);
  while (len > 0)
  {
    const ssize_t n = ::write(fd, p, len);
    if (n < 0)
    {
      if (errno == EINTR)
        continue;
      return false;
    }
    if (n == 0)
      return false;
    p += n;
    len -= static_cast<size_t>(n);
  }
  return true;
}

int OpenTmpFile(const std::string &path)
{
  return ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
}

// 目录项也要落盘：只 rename 不 fsync 目录，掉电后可能看不到新文件
bool FsyncDir(const std::string &dir)
{
  const int fd = ::open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (fd < 0)
    return false;
  const bool ok = (::fsync(fd) == 0);
  ::close(fd);
  return ok;
}

// 扫 Annex-B 起始码，判断码流里是否已有某类 NAL（参数集补齐用）
bool HasNalType(const uint8_t *data, size_t len, CodingType codec, int type)
{
  if (!data)
    return false;
  size_t i = 0;
  while (i + 3 < len)
  {
    if (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1)
    {
      const size_t nal = i + 3;
      if (nal < len)
      {
        const int t = (codec == VIDEO_CodingH264) ? (data[nal] & 0x1F)
                                                  : ((data[nal] >> 1) & 0x3F);
        if (t == type)
          return true;
      }
      i = nal + 1;
      continue;
    }
    ++i;
  }
  return false;
}

// mkdir -p（相对 / 绝对路径都支持）。已存在且是目录不算失败。
bool EnsureDir(const std::string &path)
{
  if (path.empty())
    return false;
  std::string cur;
  for (size_t i = 0; i < path.size(); ++i)
  {
    cur += path[i];
    if (path[i] == '/' || i + 1 == path.size())
    {
      std::string d = cur;
      while (d.size() > 1 && d[d.size() - 1] == '/')
        d.erase(d.size() - 1);
      if (d.empty() || d == "/")
        continue;
      if (::mkdir(d.c_str(), 0755) != 0 && errno != EEXIST)
      {
        struct stat st;
        if (::stat(d.c_str(), &st) != 0 || !S_ISDIR(st.st_mode))
          return false;
      }
    }
  }
  return true;
}

uint64_t FreeBytes(const std::string &dir)
{
  struct statvfs vfs;
  if (::statvfs(dir.c_str(), &vfs) != 0)
    return 0;
  return static_cast<uint64_t>(vfs.f_bavail) * static_cast<uint64_t>(vfs.f_frsize);
}

int64_t NowMs()
{
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

// 读 /proc/meminfo：MemTotal / MemAvailable（单位 MB）。
// 老内核没有 MemAvailable 时退化成 MemFree + Buffers + Cached（与内核估算口径一致）。
void ReadMemInfo(uint64_t &total_mb, uint64_t &avail_mb)
{
  total_mb = 0;
  avail_mb = 0;
  FILE *fp = std::fopen("/proc/meminfo", "r");
  if (!fp)
    return;
  uint64_t total_kb = 0, avail_kb = 0, free_kb = 0, buffers_kb = 0, cached_kb = 0;
  char line[256];
  while (std::fgets(line, sizeof(line), fp))
  {
    unsigned long long v = 0;
    if (std::sscanf(line, "MemTotal: %llu kB", &v) == 1)
      total_kb = v;
    else if (std::sscanf(line, "MemAvailable: %llu kB", &v) == 1)
      avail_kb = v;
    else if (std::sscanf(line, "MemFree: %llu kB", &v) == 1)
      free_kb = v;
    else if (std::sscanf(line, "Buffers: %llu kB", &v) == 1)
      buffers_kb = v;
    else if (std::sscanf(line, "Cached: %llu kB", &v) == 1)
      cached_kb = v;
  }
  std::fclose(fp);
  if (avail_kb == 0)
    avail_kb = free_kb + buffers_kb + cached_kb;
  total_mb = total_kb / 1024;
  avail_mb = avail_kb / 1024;
}

bool EndsWith(const std::string &s, const std::string &suffix)
{
  return s.size() >= suffix.size() &&
         s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

struct RecFile
{
  std::string path;
  time_t mtime;
};

// 按 mtime 升序；mtime 相同（同一秒内切出多段）时用文件名兜底，
// 保证删除顺序确定 —— std::sort 不稳定，只比 mtime 可能删到「不是最旧」的那一段。
bool ByMtimeAsc(const RecFile &a, const RecFile &b)
{
  if (a.mtime != b.mtime)
    return a.mtime < b.mtime;
  return a.path < b.path;
}

// 只列本节点写出的文件（前缀 = stream_ + "_"，后缀 = 三种 format 的录像扩展名），
// 不碰目录里别人的东西
void ListRecordings(const std::string &dir, const std::string &prefix,
                    std::vector<RecFile> &out)
{
  out.clear();
  DIR *d = ::opendir(dir.c_str());
  if (!d)
    return;
  struct dirent *e = NULL;
  while ((e = ::readdir(d)) != NULL)
  {
    const std::string name = e->d_name;
    if (name.size() <= prefix.size())
      continue;
    if (name.compare(0, prefix.size(), prefix) != 0)
      continue;
    if (!IsRecordingName(name))
      continue;
    RecFile f;
    f.path = dir + "/" + name;
    struct stat st;
    if (::stat(f.path.c_str(), &st) != 0)
      continue;
    f.mtime = st.st_mtime;
    out.push_back(f);
  }
  ::closedir(d);
}

} // namespace

RecordNode::RecordNode() : running_(false), live_enable_(true), param_ready_(false),
                           param_probe_giveup_(false) {}

RecordNode::~RecordNode() { stop(); }

void RecordNode::start()
{
  if (running_.exchange(true))
    return;

  if (enable_)
    std::cout << "[" << get_full_name() << "] 录像目录: " << dir_
              << "（前缀 " << stream_ << "_，格式 " << FormatName(format_)
              << "，单段 " << segment_seconds_ << "s）" << std::endl;

  thread_ = std::thread(&RecordNode::run, this);
  std::cout << "[" << get_full_name() << "] Record Node Started." << std::endl;
}

void RecordNode::stop()
{
  if (!running_.exchange(false))
    return;

  // 队列 getBlock 有 100ms 超时兜底，线程会自己退出；run() 退出前提交最后一段
  if (thread_.joinable())
    thread_.join();

  std::cout << "[" << get_full_name() << "] Record Node Stopped（累计写入 "
            << segments_ << " 段）." << std::endl;
}

void RecordNode::create(int channel_id, const std::string &name)
{
  channel_id_ = channel_id;
  m_name = name + std::to_string(channel_id);
  // 消费上游（push）传下来的块，与 PushNode / PrintNode 一致用 USER 队列
  m_queue.InitQueue(m_name, 20, pool::QueueType::USER);
}

void RecordNode::set_data(const char *config_str)
{
  std::lock_guard<std::mutex> lock(cfg_mtx_);
  if (!config_str)
  {
    std::cerr << "Config string is null!" << std::endl;
    return;
  }

  try
  {
    json j = json::parse(config_str);
    // 兼容 {"record": {...}} 与直接 {...}
    if (j.contains("record") && j["record"].is_object())
      j = j["record"];
    cfg_ = j;

    enable_ = j.value("enable", enable_);
    // 运行期开关以配置为起点（之后由通信指令 record.enable 改；enable_ 保持配置镜像）
    live_enable_.store(enable_);
    format_ = ParseFormat(j.value("format", std::string(FormatName(format_))),
                          format_);
    dir_ = j.value("dir", dir_);
    stream_ = j.value("stream", stream_);
    segment_seconds_ = j.value("segment_seconds", segment_seconds_);
    max_files_ = j.value("max_files", max_files_);
    retention_days_ = j.value("retention_days", retention_days_);
    min_free_mb_ = j.value("min_free_mb", min_free_mb_);
    min_free_mem_percent_ = j.value("min_free_mem_percent", min_free_mem_percent_);
    min_free_mem_mb_ = j.value("min_free_mem_mb", min_free_mem_mb_);

    if (segment_seconds_ <= 0)
    {
      std::cerr << "[RecordNode] segment_seconds 取值非法: " << segment_seconds_
                << "，回退 300" << std::endl;
      segment_seconds_ = 300;
    }
    if (max_files_ < 0)
      max_files_ = 0;
    if (retention_days_ < 0)
      retention_days_ = 0;
    if (min_free_mb_ < 0)
      min_free_mb_ = 0;
    if (min_free_mem_percent_ < 0)
      min_free_mem_percent_ = 0;
    if (min_free_mem_percent_ > 99)
    {
      std::cerr << "[RecordNode] min_free_mem_percent 取值过大: "
                << min_free_mem_percent_ << "，按 99 处理" << std::endl;
      min_free_mem_percent_ = 99;
    }
    if (min_free_mem_mb_ < 0)
      min_free_mem_mb_ = 0;
    if (dir_.empty())
      dir_ = "recordings";
    if (stream_.empty())
      stream_ = "rec";

    std::cout << "[RecordNode] 录像配置已加载: enable="
              << (enable_ ? "true" : "false") << " format="
              << FormatName(format_) << " dir=" << dir_
              << " stream=" << stream_ << " segment=" << segment_seconds_
              << "s max_files=" << max_files_
              << " retention_days=" << retention_days_
              << " min_free_mb=" << min_free_mb_
              << " min_free_mem_percent=" << min_free_mem_percent_ << "%"
              << " min_free_mem_mb=" << min_free_mem_mb_ << std::endl;

    // nv12 落的是无压缩裸帧：把量级提前讲清楚，避免"配了 300s 才发现盘满"
    if (enable_ && format_ == Format::NV12)
      std::cerr << "[RecordNode] 注意: format=nv12 是无压缩裸帧（1080p30 ≈ 93 MB/s，"
                   "720p30 ≈ 41 MB/s）。按当前 segment_seconds="
                << segment_seconds_
                << "s，1080p 单段约 " << (93.0 * segment_seconds_ / 1024.0)
                << " GB；建议 segment_seconds ≤ 60 并配好 max_files / min_free_mb，"
                   "需要长期归档请改用 fmp4" << std::endl;
  }
  catch (const json::parse_error &e)
  {
    std::cerr << "JSON Parse Error: " << e.what() << std::endl;
  }
  catch (const json::type_error &e)
  {
    std::cerr << "JSON Type Error: " << e.what() << std::endl;
  }
}

// ==========================================
// 运行期录像开关（2026-12-09，通信指令 record.enable 的落点）
//
// 只改一个 atomic：真正的"开始 / 收口"是录制线程在帧边界做的（run() 的跃变段）。
// 这样调用方线程永远不碰 muxer_ / fd_ / 段状态，也就不存在"正在写第一段时被
// 另一个线程 rename 掉"的竞态。
// ==========================================
bool RecordNode::hot_set_enabled(bool on, std::string *err)
{
  if (err != NULL)
    err->clear();

  // 为什么不在"节点没 start"时拒单：这个开关的语义是**目标状态**（要不要录），
  // 而不是"立即执行一次动作"。节点还没 start（链路正在建 / 重建）时把目标状态
  // 记下来，启动后由 run() 自然生效 —— 拒单反而会让云端看到一个假的失败。
  const bool started = running_.load();
  const bool before = live_enable_.exchange(on);
  if (before == on)
    return true; // 幂等：云端重试同一条命令不算错，也不必重复打日志

  std::cout << "[" << get_full_name() << "] 热更: record.enable="
            << (on ? "true" : "false")
            << (started ? (on ? "（录制线程从下个 IDR 起开新段）"
                              : "（录制线程把当前段收口后停止）")
                        : "（节点还没 start，启动后生效）")
            << std::endl;
  return true;
}

bool RecordNode::hot_apply_patch(const std::string &patch_json, std::string *err)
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
  if (!patch.is_object() || !patch.contains("enable"))
  {
    if (err != NULL)
      *err = "patch: record 只认 {\"enable\":true|false}";
    return false;
  }
  if (!patch["enable"].is_boolean())
  {
    if (err != NULL)
      *err = "patch: enable 必须是 true / false";
    return false;
  }
  return hot_set_enabled(patch["enable"].get<bool>(), err);
}

void RecordNode::observe_packet(const EncodedPacket &pkt)
{
  // 已经攒齐 / 已放弃 → 什么都不做（push 那边也据此停止发布码流，回到零开销）
  if (param_ready_.load() || param_probe_giveup_.load())
    return;
  if (pkt.data.empty())
    return;

  codec_ = pkt.codec;
  Mp4Muxer::CollectParamSets(pkt, vps_, sps_, pps_);

  const bool ok = (codec_ == VIDEO_CodingH264) ? (!sps_.empty() && !pps_.empty())
                                              : (!vps_.empty() && !sps_.empty() && !pps_.empty());
  if (ok)
  {
    param_ready_.store(true);
    std::cout << "[" << get_full_name() << "] 参数集已就绪（"
              << (codec_ == VIDEO_CodingH264 ? "SPS+PPS" : "VPS+SPS+PPS")
              << "，各 " << vps_.size() << "/" << sps_.size() << "/" << pps_.size()
              << " B）→ 运行期开录可直接开段，此后不再索取码流" << std::endl;
    return;
  }

  // 兜底：正常流在启动后 1~2 个 GOP 内必带参数集；一直不带说明这条链路
  // 本来也封不了 MP4（例如编码器没开 repeat headers 且流早已越过起点）。
  // 不要无限索取码流 —— 那会让"没在录"的链路白付每帧一次 EncodedPacket 分配。
  ++param_probe_frames_;
  if (param_probe_frames_ >= 600)
  {
    param_probe_giveup_.store(true);
    std::cerr << "[" << get_full_name()
              << "] 连续 600 帧都没在码流里见到参数集（VPS/SPS/PPS），停止索取码流；"
                 "此时打开录制会以\"参数集不完整\"失败 —— 请让录制从启动时就 enable=true，"
                 "或确认编码器打开了 repeat headers"
              << std::endl;
  }
}

void RecordNode::run()
{
  // 运行期开关的"上一帧状态"：只活在本线程 —— 用来在**刚被关掉**的那一帧把当前段
  // 收口（否则 .tmp 永远不 rename，文件打不开，且没人报错）
  bool was_on = live_enable_.load();

  while (running_.load())
  {
    // 0. 开关跃变（通信指令 record.enable，2026-12-09）
    //   · 关 → 开：什么都不用做 —— 下面 handle_packet() 的"没开段 → 等 IDR"逻辑
    //     天然从下一个关键帧开新段（参数集在停止时清过，会重新攒）
    //   · 开 → 关：必须**在这里**收口。收口要写 trailer + fsync + rename，
    //     只能由正在写段的线程做，不能从下发命令的线程去 close_segment()
    const bool on = live_enable_.load();
    if (was_on && !on)
    {
      close_segment(true);
      // ★ 不清 vps_/sps_/pps_：编码器会话没变，参数集还是那一份 —— 清掉之后
      //   再开录会「参数集不完整」（MPP 只在流启动时带 VPS/SPS/PPS）。
      std::cout << "[" << get_full_name() << "] 录制已按命令停止（当前段已收口，累计 "
                << segments_ << " 段）" << std::endl;
    }
    else if (!was_on && on)
    {
      std::cout << "[" << get_full_name() << "] 录制已按命令开始（"
                << (format_ == Format::NV12 ? "下一帧" : "下一个 IDR") << "起开新段）"
                << std::endl;
    }
    was_on = on;

    pool::MemBlock *block = m_queue.getBlock(100);
    if (!block)
      continue;

    profile::NodeProfiler *profiler = profile::get_profiler(block);
    if (profiler)
      profiler->begin(m_name);

    if (on && format_ == Format::NV12)
    {
      // nv12 落原始帧：不依赖编码器，只要上游有 "nv12" 槽位
      FrameBuffer *fb =
          block->_memMeta ? block->_memMeta->data<FrameBuffer *>("nv12") : NULL;
      if (fb)
      {
        handle_frame(*fb);
      }
      else if (!warned_missing_frame_)
      {
        warned_missing_frame_ = true;
        std::cerr << "[" << get_full_name()
                  << "] 块上没有 nv12 帧（format=nv12 需要接在采集/处理节点之后，"
                     "如 vi → record）：本段不录像" << std::endl;
      }
    }
    else if (on)
    {
      EncodedPacket *pkt = NULL;
      if (block->_memMeta)
        pkt = block->_memMeta->data<EncodedPacket *>("encoded");
      if (pkt)
      {
        handle_packet(*pkt);
      }
      else if (!warned_missing_pkt_)
      {
        warned_missing_pkt_ = true;
        std::cerr << "[" << get_full_name()
                  << "] 块上没有编码包（enc 槽位为空）：录像节点必须接在 push 之后"
                  << "（push 负责编码并发布 EncodedPacket），本段不录像" << std::endl;
      }
    }
    else if (format_ != Format::NV12)
    {
      // 没在录：只**观察**码流攒参数集（不写盘、不建文件）。
      // 为什么非做不可：MPP 只在流启动后的头几个 IDR 里带 VPS/SPS/PPS，之后不再带；
      // 默认配置 record.enable=false，若不在关闭期攒，运行期一开录就是
      // "参数集不完整 → 封装器打开失败"（实测，TESTLOG §5.89）。
      EncodedPacket *pkt = NULL;
      if (block->_memMeta)
        pkt = block->_memMeta->data<EncodedPacket *>("encoded");
      if (pkt)
        observe_packet(*pkt);
    }

    if (profiler)
      profiler->end(m_name);

    push_input_pipe(block);
    m_queue.release(block);
  }

  // 正常停止：把最后一段收口（写 trailer + fsync + 原子 rename）
  close_segment(true);
}

void RecordNode::handle_packet(const EncodedPacket &pkt)
{
  // 内存水位优先：不达标就先把当前段收口（已录内容不丢），然后暂停；
  // 恢复后走下面的「等 IDR」逻辑，从下一个关键帧起开新段。
  if (!watermark_ok())
    return;

  if (pkt.data.empty())
    return; // 首帧只打开编码器 / 编码失败，没有码流

  codec_ = pkt.codec;

  if (!segment_open())
  {
    // 打开之前先攒参数集：fmp4 要生成 extradata；es 在段首补齐 VPS/SPS/PPS，
    // 保证每个裸流分段都能独立解码（MPP 只在 IDR 前带参数集，不能指望每个 IDR 都带）。
    Mp4Muxer::CollectParamSets(pkt, vps_, sps_, pps_);
    if (!pkt.keyframe)
      return; // 段首必须是 IDR，否则播放器 / 解码器起不来
    if (!open_segment(pkt))
    {
      if (!warned_no_idr_)
      {
        warned_no_idr_ = true;
        std::cerr << "[" << get_full_name()
                  << "] 收到 IDR 但参数集不全或封装器打开失败，继续等待下一段"
                  << std::endl;
      }
      return;
    }
  }
  else if (pkt.keyframe && segment_seconds_ > 0 &&
           NowMs() - seg_start_ms_ >=
               static_cast<int64_t>(segment_seconds_) * 1000)
  {
    // 到时长且正好是关键帧：收口当前段，从这个 IDR 起开新段
    close_segment(true);
    if (!open_segment(pkt))
      return;
  }

  const bool ok = (format_ == Format::FMP4) ? muxer_.write(pkt) : write_es(pkt);
  if (!ok)
  {
    // fmp4：只带参数集 / 无有效 NAL 的包会走到这里，不致命；
    // es：写文件失败（如 ENOSPC），丢弃本段，等下一个 IDR 重开。
    if (format_ == Format::ES)
      close_segment(false);
    return;
  }
  ++frames_;
}

void RecordNode::handle_frame(const FrameBuffer &fb)
{
  if (!watermark_ok())
    return;

  if (fb.fmt != PixelFormat::FMT_NV12 || fb.width <= 0 || fb.height <= 0 ||
      (fb.height & 1) != 0 || !fb.data[0] || !fb.data[1])
  {
    if (!warned_bad_frame_)
    {
      warned_bad_frame_ = true;
      std::cerr << "[" << get_full_name()
                << "] 帧不是可写的 NV12（fmt=" << static_cast<int>(fb.fmt) << ", "
                << fb.width << "x" << fb.height
                << "）：format=nv12 只接受 NV12 帧，本段不录像" << std::endl;
    }
    return;
  }

  if (!segment_open())
  {
    if (!open_nv12_segment(fb))
      return;
  }
  else if (segment_seconds_ > 0 &&
           NowMs() - seg_start_ms_ >=
               static_cast<int64_t>(segment_seconds_) * 1000)
  {
    // 裸帧没有关键帧概念：到时长就在本帧边界切段
    close_segment(true);
    if (!open_nv12_segment(fb))
      return;
  }

  if (!write_nv12(fb))
  {
    close_segment(false);
    return;
  }
  ++frames_;
}

bool RecordNode::watermark_ok()
{
  if (!mem_has_room())
  {
    if (segment_open())
    {
      std::cerr << "[" << get_full_name() << "] 可用内存 " << mem_available_mb_
                << " MB 低于阈值 " << mem_need_mb() << " MB（总内存 "
                << mem_total_mb_ << " MB，min_free_mem_percent="
                << min_free_mem_percent_ << "%，min_free_mem_mb="
                << min_free_mem_mb_ << "），停止录制：当前段已收口"
                << std::endl;
      close_segment(true);
    }
    if (!warned_mem_pause_)
    {
      warned_mem_pause_ = true;
      std::cerr << "[" << get_full_name()
                << "] 内存不足，暂停录制（恢复后继续；fmp4/es 从下一个关键帧起新段）"
                << std::endl;
    }
    return false;
  }
  if (warned_mem_pause_)
  {
    warned_mem_pause_ = false;
    std::cout << "[" << get_full_name() << "] 可用内存恢复到 "
              << mem_available_mb_ << " MB，继续录制" << std::endl;
  }
  return true;
}

bool RecordNode::prepare_segment(const std::string &ext)
{
  // 上一次目录/磁盘检查失败的退避窗口内直接放弃：不重复 statvfs、不重复刷日志
  const int64_t now = NowMs();
  if (io_retry_after_ms_ > 0 && now < io_retry_after_ms_)
    return false;

  if (!EnsureDir(dir_))
  {
    std::cerr << "[" << get_full_name() << "] 无法创建录像目录: " << dir_
              << "（" << kIoRetryMs / 1000 << "s 内不再重试）" << std::endl;
    io_retry_after_ms_ = now + kIoRetryMs;
    return false;
  }
  if (!disk_has_room())
  {
    std::cerr << "[" << get_full_name()
              << "] 磁盘剩余空间低于 min_free_mb=" << min_free_mb_
              << "，暂停录像（删除旧分段后仍不足，" << kIoRetryMs / 1000
              << "s 内不再重试）" << std::endl;
    io_retry_after_ms_ = now + kIoRetryMs;
    return false;
  }

  cur_path_ = make_final_path(ext);
  tmp_path_ = cur_path_ + ".tmp";
  seg_start_ms_ = NowMs();
  seg_start_wall_ = ::time(NULL);
  seg_bytes_ = 0;
  frames_ = 0;
  seg_first_pkt_ = true;
  return true;
}

bool RecordNode::open_segment(const EncodedPacket &pkt)
{
  // es：段首必须自带参数集（本节点会给段首补 VPS/SPS/PPS），攒不齐就别开盘 ——
  // 否则落下来的是一个「离开前一段就解不开」的裸流文件，看起来录成功、实际不可用。
  // fmp4 不需要这层检查：Mp4Muxer::open 自己会校验 extradata。
  if (format_ == Format::ES)
  {
    const bool hevc = (pkt.codec != VIDEO_CodingH264);
    const bool ps_ok = !sps_.empty() && !pps_.empty() && (!hevc || !vps_.empty());
    if (!ps_ok)
    {
      if (!warned_no_param_sets_)
      {
        warned_no_param_sets_ = true;
        std::cerr << "[" << get_full_name()
                  << "] es: 还没攒到完整参数集（VPS/SPS/PPS），先不开新段"
                  << std::endl;
      }
      return false;
    }
  }

  // fmp4 固定 .mp4；es 的扩展名跟编码类型走（裸流靠扩展名告诉播放器怎么解）
  std::string ext = ".mp4";
  if (format_ == Format::ES)
    ext = (pkt.codec == VIDEO_CodingH264) ? ".h264" : ".h265";
  if (!prepare_segment(ext))
    return false;

  const int fps = pkt.fps > 0 ? pkt.fps : 30;
  if (format_ == Format::FMP4)
  {
    if (!muxer_.open(tmp_path_, pkt.codec, pkt.width, pkt.height, fps, vps_,
                     sps_, pps_))
    {
      std::cerr << "[" << get_full_name()
                << "] MP4 封装器打开失败: " << tmp_path_ << std::endl;
      tmp_path_.clear();
      cur_path_.clear();
      return false;
    }
  }
  else
  {
    fd_ = OpenTmpFile(tmp_path_);
    if (fd_ < 0)
    {
      std::cerr << "[" << get_full_name() << "] 无法创建录像文件: " << tmp_path_
                << "（" << std::strerror(errno) << "）" << std::endl;
      tmp_path_.clear();
      cur_path_.clear();
      return false;
    }
  }

  seg_width_ = pkt.width;
  seg_height_ = pkt.height;
  std::cout << "[" << get_full_name() << "] 开始录像: " << cur_path_ << " ("
            << pkt.width << "x" << pkt.height << ", "
            << (pkt.codec == VIDEO_CodingH264 ? "h264" : "h265") << ", " << fps
            << "fps" << (format_ == Format::ES ? "，Annex-B 裸流" : "") << ")"
            << std::endl;
  return true;
}

bool RecordNode::open_nv12_segment(const FrameBuffer &fb)
{
  if (!prepare_segment(".nv12"))
    return false;

  fd_ = OpenTmpFile(tmp_path_);
  if (fd_ < 0)
  {
    std::cerr << "[" << get_full_name() << "] 无法创建录像文件: " << tmp_path_
              << "（" << std::strerror(errno) << "）" << std::endl;
    tmp_path_.clear();
    cur_path_.clear();
    return false;
  }

  seg_width_ = fb.width;
  seg_height_ = fb.height;
  const size_t frame_bytes =
      static_cast<size_t>(fb.width) * static_cast<size_t>(fb.height) * 3 / 2;
  std::cout << "[" << get_full_name() << "] 开始录像: " << cur_path_ << " ("
            << fb.width << "x" << fb.height << ", nv12 裸帧, 单帧 "
            << (frame_bytes / 1024) << " KB)" << std::endl;
  return true;
}

bool RecordNode::write_es(const EncodedPacket &pkt)
{
  if (fd_ < 0)
    return false;

  if (seg_first_pkt_)
  {
    seg_first_pkt_ = false;
    // 段首补齐参数集：MPP 只在部分 IDR 前带 VPS/SPS/PPS，而裸流分段必须
    // 能"从本段第一帧独立解码"，否则切段之后的分段都起不来。
    const uint8_t sc[4] = {0, 0, 0, 1};
    struct ParamSet
    {
      const std::vector<uint8_t> *data;
      int type;
    };
    ParamSet sets[3];
    int count = 0;
    if (pkt.codec == VIDEO_CodingH264)
    {
      sets[count].data = &sps_;
      sets[count].type = 7; // SPS
      ++count;
      sets[count].data = &pps_;
      sets[count].type = 8; // PPS
      ++count;
    }
    else
    {
      sets[count].data = &vps_;
      sets[count].type = 32; // VPS
      ++count;
      sets[count].data = &sps_;
      sets[count].type = 33; // SPS
      ++count;
      sets[count].data = &pps_;
      sets[count].type = 34; // PPS
      ++count;
    }
    for (int i = 0; i < count; ++i)
    {
      const std::vector<uint8_t> &ps = *sets[i].data;
      if (ps.empty())
        continue;
      if (HasNalType(pkt.data.data(), pkt.data.size(), pkt.codec,
                     sets[i].type))
        continue; // 本帧已经带了，不重复写
      if (!WriteAll(fd_, sc, sizeof(sc)) ||
          !WriteAll(fd_, ps.data(), ps.size()))
        return false;
      seg_bytes_ += sizeof(sc) + ps.size();
    }
  }

  if (!WriteAll(fd_, pkt.data.data(), pkt.data.size()))
    return false;
  seg_bytes_ += pkt.data.size();
  return true;
}

bool RecordNode::write_nv12(const FrameBuffer &fb)
{
  if (fd_ < 0)
    return false;

  const int w = fb.width;
  const int h = fb.height;
  const size_t y_size = static_cast<size_t>(w) * static_cast<size_t>(h);
  const size_t uv_size = y_size / 2;

  bool ok = false;
  if (fb.stride[0] == w && fb.stride[1] == w)
  {
    // 紧凑布局（本工程常见：1920x1080 / 1024x576 都能被 align 16 整除）：
    // Y 平面与 UV 平面都按行宽直接写，不需要重排
    ok = WriteAll(fd_, fb.data[0], y_size) &&
         WriteAll(fd_, fb.data[1], uv_size);
  }
  else
  {
    // 行宽有对齐填充：逐行剥掉 padding，写成标准紧凑 NV12，
    // 这样 `ffplay -f rawvideo -pixel_format nv12 -video_size WxH` 能直接播
    nv12_buf_.resize(y_size + uv_size);
    for (int y = 0; y < h; ++y)
      std::memcpy(&nv12_buf_[static_cast<size_t>(y) * w],
                  fb.data[0] + static_cast<size_t>(y) * fb.stride[0],
                  static_cast<size_t>(w));
    for (int y = 0; y < h / 2; ++y)
      std::memcpy(&nv12_buf_[y_size + static_cast<size_t>(y) * w],
                  fb.data[1] + static_cast<size_t>(y) * fb.stride[1],
                  static_cast<size_t>(w));
    ok = WriteAll(fd_, nv12_buf_.data(), nv12_buf_.size());
  }
  if (!ok)
    return false;
  seg_bytes_ += y_size + uv_size;
  return true;
}

bool RecordNode::write_sidecar(const std::string &final_path)
{
  const int64_t dur_ms = (seg_start_ms_ > 0) ? (NowMs() - seg_start_ms_) : 0;
  const double dur = dur_ms > 0 ? static_cast<double>(dur_ms) / 1000.0 : 0.0;
  const int fps = (dur_ms >= 200 && frames_ > 0)
                      ? static_cast<int>(static_cast<double>(frames_) / dur + 0.5)
                      : 0;

  char head[512];
  std::snprintf(head, sizeof(head),
                "{\n"
                "  \"format\": \"nv12\",\n"
                "  \"pixel_format\": \"nv12\",\n"
                "  \"width\": %d,\n"
                "  \"height\": %d,\n"
                "  \"frames\": %llu,\n"
                "  \"bytes\": %llu,\n"
                "  \"duration_seconds\": %.3f,\n"
                "  \"fps_estimated\": %d,\n"
                "  \"segment_seconds\": %d,\n"
                "  \"start_epoch\": %lld,\n",
                seg_width_, seg_height_,
                static_cast<unsigned long long>(frames_),
                static_cast<unsigned long long>(seg_bytes_), dur, fps,
                segment_seconds_, static_cast<long long>(seg_start_wall_));

  // 文件名只取 basename：目录可能很长，写进 json 不方便肉眼对照
  const size_t slash = final_path.find_last_of('/');
  const std::string base =
      (slash == std::string::npos) ? final_path : final_path.substr(slash + 1);

  std::string fps_arg;
  if (fps > 0)
    fps_arg = " -framerate " + std::to_string(fps);

  char play[768];
  std::snprintf(play, sizeof(play),
                "  \"file\": \"%s\",\n"
                "  \"play\": \"ffplay -f rawvideo -pixel_format nv12 "
                "-video_size %dx%d%s %s\",\n"
                "  \"decode\": \"ffmpeg -f rawvideo -pixel_format nv12 "
                "-video_size %dx%d%s -i %s -f null -\"\n}\n",
                base.c_str(), seg_width_, seg_height_, fps_arg.c_str(),
                base.c_str(), seg_width_, seg_height_, fps_arg.c_str(),
                base.c_str());

  std::string js(head);
  js += play;

  const std::string side_tmp = final_path + ".json.tmp";
  const std::string side_final = final_path + ".json";
  const int fd = OpenTmpFile(side_tmp);
  if (fd < 0)
  {
    std::cerr << "[" << get_full_name()
              << "] nv12 元数据创建失败: " << side_tmp << "（"
              << std::strerror(errno) << "）" << std::endl;
    return false;
  }
  bool ok = WriteAll(fd, js.data(), js.size()) && (::fsync(fd) == 0);
  if (::close(fd) != 0)
    ok = false;
  if (!ok || ::rename(side_tmp.c_str(), side_final.c_str()) != 0)
  {
    ::unlink(side_tmp.c_str());
    std::cerr << "[" << get_full_name()
              << "] nv12 元数据写入失败: " << side_final << std::endl;
    return false;
  }
  return true;
}

void RecordNode::close_segment(bool commit)
{
  const std::string final_path = cur_path_;
  const std::string tmp = tmp_path_;
  const Format fmt = format_;

  if (fmt == Format::FMP4 && muxer_.is_open())
  {
    // 0 帧的段（刚开盘就收到退出信号 / 只来过参数集包）：不留一个空 mp4
    if (commit && frames_ > 0)
    {
      const uint64_t bytes = muxer_.bytes_written();
      if (muxer_.close_and_commit(final_path))
      {
        ++segments_;
        std::cout << "[" << get_full_name() << "] 录像分段完成: " << final_path
                  << " (" << frames_ << " 帧, " << (bytes / 1024) << " KB, "
                  << FormatName(fmt) << ")" << std::endl;
        apply_retention();
      }
      else
      {
        std::cerr << "[" << get_full_name()
                  << "] 录像分段落盘失败: " << final_path << std::endl;
      }
    }
    else
    {
      muxer_.abort_and_remove();
    }
  }
  else if (fd_ >= 0)
  {
    // es / nv12：自己管 fd，收口 = fsync → close → rename（nv12 再带 .json）
    // 0 帧的段按「丢弃」处理：不留空 .h265/.nv12 与 frames=0 的 sidecar
    if (commit && frames_ == 0)
      commit = false;

    bool ok = true;
    if (commit)
    {
      if (::fsync(fd_) != 0)
        ok = false;
      if (::close(fd_) != 0)
        ok = false;
    }
    else
    {
      ::close(fd_);
    }
    fd_ = -1;

    if (!commit)
    {
      ::unlink(tmp.c_str());
    }
    else
    {
      if (ok && fmt == Format::NV12)
        ok = write_sidecar(final_path);
      if (ok)
        ok = (::rename(tmp.c_str(), final_path.c_str()) == 0);
      if (ok)
        FsyncDir(dir_);
      if (!ok)
      {
        // 视频文件和旁挂元数据要么都留、要么都不留，避免下游读到半个分段
        ::unlink(tmp.c_str());
        ::unlink((final_path + ".json").c_str());
        std::cerr << "[" << get_full_name()
                  << "] 录像分段落盘失败（已丢弃 .tmp）: " << final_path
                  << std::endl;
      }
      else
      {
        ++segments_;
        std::cout << "[" << get_full_name() << "] 录像分段完成: " << final_path
                  << " (" << frames_ << " 帧, " << (seg_bytes_ / 1024) << " KB, "
                  << FormatName(fmt) << ")" << std::endl;
        apply_retention();
      }
    }
  }

  cur_path_.clear();
  tmp_path_.clear();
  frames_ = 0;
  seg_bytes_ = 0;
  seg_first_pkt_ = false;
  seg_width_ = 0;
  seg_height_ = 0;
}

bool RecordNode::mem_has_room()
{
  if (min_free_mem_percent_ <= 0 && min_free_mem_mb_ <= 0)
    return true; // 两项都没配 = 不做内存判断

  // 每 1 秒最多读一次 /proc/meminfo：4 路 30fps 逐帧读会把开销白送出去
  const int64_t now = NowMs();
  if (last_mem_check_ms_ == 0 || now - last_mem_check_ms_ >= 1000)
  {
    last_mem_check_ms_ = now;
    ReadMemInfo(mem_total_mb_, mem_available_mb_);
  }
  if (mem_available_mb_ == 0)
    return true; // 读不到就放行：监控自己失败不该把录像停掉

  return mem_available_mb_ >= mem_need_mb();
}

uint64_t RecordNode::mem_need_mb() const
{
  uint64_t need_mb = 0;
  if (min_free_mem_percent_ > 0 && mem_total_mb_ > 0)
    need_mb = mem_total_mb_ * static_cast<uint64_t>(min_free_mem_percent_) / 100;
  if (min_free_mem_mb_ > 0 &&
      static_cast<uint64_t>(min_free_mem_mb_) > need_mb)
    need_mb = static_cast<uint64_t>(min_free_mem_mb_);
  return need_mb;
}

void RecordNode::apply_retention()
{
  std::vector<RecFile> files;
  ListRecordings(dir_, stream_ + "_", files);
  if (files.empty())
    return;
  std::sort(files.begin(), files.end(), ByMtimeAsc);

  size_t keep_from = 0;
  const time_t now = ::time(NULL);

  // 1) 保留天数
  if (retention_days_ > 0)
  {
    const time_t limit = static_cast<time_t>(retention_days_) * 86400;
    while (keep_from < files.size() && now - files[keep_from].mtime > limit)
    {
      std::cout << "[" << get_full_name()
                << "] 超出保留天数，删除: " << files[keep_from].path << std::endl;
      RemoveRecording(files[keep_from].path);
      ++keep_from;
    }
  }

  // 2) 文件数上限（0 = 不限制）
  if (max_files_ > 0 && files.size() - keep_from > static_cast<size_t>(max_files_))
  {
    const size_t over =
        files.size() - keep_from - static_cast<size_t>(max_files_);
    for (size_t i = 0; i < over; ++i)
    {
      std::cout << "[" << get_full_name()
                << "] 超出文件数上限，删除: " << files[keep_from + i].path
                << std::endl;
      RemoveRecording(files[keep_from + i].path);
    }
  }
}

bool RecordNode::disk_has_room()
{
  const uint64_t need =
      static_cast<uint64_t>(min_free_mb_ > 0 ? min_free_mb_ : 0) * 1024ULL * 1024ULL;
  if (need == 0)
    return true;
  if (FreeBytes(dir_) >= need)
    return true;

  // 空间不足：按时间从旧到新删本节点自己的分段，直到水位达标
  std::vector<RecFile> files;
  ListRecordings(dir_, stream_ + "_", files);
  std::sort(files.begin(), files.end(), ByMtimeAsc);
  for (size_t i = 0; i < files.size() && FreeBytes(dir_) < need; ++i)
  {
    std::cout << "[" << get_full_name()
              << "] 磁盘水位不足，删除最旧录像: " << files[i].path << std::endl;
    RemoveRecording(files[i].path);
  }
  return FreeBytes(dir_) >= need;
}

std::string RecordNode::make_final_path(const std::string &ext) const
{
  // ch0_20261130_120000.mp4 / .h265 / .nv12；同一秒内多次开关段时追加序号
  const time_t now = ::time(NULL);
  struct tm tmv;
  ::localtime_r(&now, &tmv);
  char stamp[32];
  ::strftime(stamp, sizeof(stamp), "%Y%m%d_%H%M%S", &tmv);

  const std::string base = dir_ + "/" + stream_ + "_" + stamp;
  std::string path = base + ext;
  for (int i = 1; i < 1000 && ::access(path.c_str(), F_OK) == 0; ++i)
  {
    char suffix[16];
    std::snprintf(suffix, sizeof(suffix), "_%03d", i);
    path = base + suffix + ext;
  }
  return path;
}


