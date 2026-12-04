#include "health_check.h"

#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include <json.hpp>

#include "proc_util.h"  // RunProcess（ffprobe 子进程）

namespace evs {
namespace upgrade {
namespace {

// 子进程输出压成一行短文本：它会进升级上报的 message 字段，
// 原样整块塞进去会把 MQTT 报文撑大、也没人读。
std::string TrimForReport(const std::string &s, size_t max_len = 200) {
  std::string t;
  t.reserve(s.size());
  for (size_t i = 0; i < s.size(); ++i) {
    const char c = s[i];
    t += (c == '\n' || c == '\r' || c == '\t') ? ' ' : c;
  }
  size_t b = 0;
  while (b < t.size() && t[b] == ' ') ++b;
  size_t e = t.size();
  while (e > b && t[e - 1] == ' ') --e;
  t = t.substr(b, e - b);
  if (t.size() > max_len) t = t.substr(0, max_len) + "…";
  return t;
}

bool StartsWithNoCase(const std::string &s, const char *prefix) {
  const size_t n = std::strlen(prefix);
  if (s.size() < n) return false;
  for (size_t i = 0; i < n; ++i) {
    const char a = static_cast<char>(std::tolower(static_cast<unsigned char>(s[i])));
    const char b = static_cast<char>(std::tolower(static_cast<unsigned char>(prefix[i])));
    if (a != b) return false;
  }
  return true;
}

}  // namespace

bool ParseRtspUrl(const std::string &url, std::string *host, int *port,
                  std::string *path) {
  if (host == nullptr || port == nullptr || path == nullptr) return false;
  if (!StartsWithNoCase(url, "rtsp://")) return false;

  const std::string rest = url.substr(7);
  const size_t slash = rest.find('/');
  const std::string authority = (slash == std::string::npos) ? rest : rest.substr(0, slash);
  *path = (slash == std::string::npos) ? std::string("/") : rest.substr(slash);
  if (authority.empty()) return false;

  const size_t colon = authority.rfind(':');
  if (colon == std::string::npos) {
    *host = authority;
    *port = 554;
  } else {
    *host = authority.substr(0, colon);
    const std::string port_text = authority.substr(colon + 1);
    if (port_text.empty()) return false;
    const int p = std::atoi(port_text.c_str());
    if (p <= 0 || p > 65535) return false;
    *port = p;
  }
  return !host->empty();
}

HealthChecker::HealthChecker() {}

HealthChecker::HealthChecker(const HealthConfig &cfg) : cfg_(cfg) {}

HealthResult HealthChecker::CheckPort(int timeout_sec) const {
  HealthResult r;
  std::string host;
  int port = 0;
  std::string path;
  if (!ParseRtspUrl(cfg_.rtsp_url, &host, &port, &path)) {
    r.detail = "health.rtsp_url 非法（需要 rtsp://host[:port]/path）: '" +
               cfg_.rtsp_url + "'";
    return r;
  }

  struct addrinfo hints;
  std::memset(&hints, 0, sizeof(hints));
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  struct addrinfo *res = nullptr;
  const std::string port_text = std::to_string(port);
  const int gai = ::getaddrinfo(host.c_str(), port_text.c_str(), &hints, &res);
  if (gai != 0) {
    r.detail = "解析 " + host + " 失败: " + gai_strerror(gai);
    return r;
  }

  bool connected = false;
  std::string last_err = "没有可用的地址";
  for (struct addrinfo *it = res; it != nullptr && !connected;
       it = it->ai_next) {
    const int fd = ::socket(it->ai_family, it->ai_socktype, it->ai_protocol);
    if (fd < 0) {
      last_err = std::string("socket 失败: ") + std::strerror(errno);
      continue;
    }
    // 非阻塞 connect + poll：避免在不可达地址上卡住 probe_timeout 之外的时间
    const int flags = ::fcntl(fd, F_GETFL, 0);
    ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    int rc = ::connect(fd, it->ai_addr, it->ai_addrlen);
    if (rc != 0 && errno == EINPROGRESS) {
      struct pollfd pfd;
      pfd.fd = fd;
      pfd.events = POLLOUT;
      pfd.revents = 0;
      const int wait_ms = (timeout_sec > 0 ? timeout_sec : 3) * 1000;
      rc = ::poll(&pfd, 1, wait_ms);
      if (rc == 0) {
        last_err = "连接超时（" + std::to_string(wait_ms) + " ms）";
      } else if (rc > 0) {
        int so_err = 0;
        socklen_t len = sizeof(so_err);
        if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &len) == 0 && so_err == 0) {
          connected = true;
        } else {
          last_err = std::string("connect 失败: ") + std::strerror(so_err);
        }
      } else {
        last_err = std::string("poll 失败: ") + std::strerror(errno);
      }
    } else if (rc == 0) {
      connected = true;
    } else {
      last_err = std::string("connect 失败: ") + std::strerror(errno);
    }
    ::close(fd);
  }
  ::freeaddrinfo(res);

  r.port_alive = connected;
  r.ok = connected;
  r.detail = connected ? ("TCP " + host + ":" + std::to_string(port) + " 可达")
                       : ("TCP " + host + ":" + std::to_string(port) + " 不可达: " +
                          last_err);
  return r;
}

// 判据 2/3：首帧 + 帧率（§7.1）。
//
// 做法：拉 <probe_timeout_sec> 秒的 RTSP，用 ffprobe 数实际解出的视频帧数，
// fps = 帧数 / 秒数。三条判据里这是最"重"的一条，但它才是唯一能发现
// 「进程活着、端口开着、但解码/送流全废」的手段 —— 端口探活做不到这件事。
//
// 为什么用 -count_frames 而不是读流里的 avg_frame_rate：后者是 SDP 里的**声明值**，
// 编码器挂死时它照样报 25，属于"报喜不报忧"的指标。
HealthResult HealthChecker::CheckFps() const {
  HealthResult r;
  std::string host;
  int port = 0;
  std::string path;
  if (!ParseRtspUrl(cfg_.rtsp_url, &host, &port, &path)) {
    r.detail = "health.rtsp_url 非法（需要 rtsp://host[:port]/path）: '" +
               cfg_.rtsp_url + "'";
    return r;
  }

  std::string ffprobe = cfg_.ffprobe_path;
  if (ffprobe.empty()) ffprobe = FindInPath("ffprobe");
  if (ffprobe.empty()) {
    r.detail =
        "找不到 ffprobe：health.ffprobe_path 必须写绝对路径"
        "（板端 ffprobe 在 3rdparty/<平台>/ffmpeg/bin/ 下，不在 PATH 里）";
    return r;
  }
  if (!IsExecutable(ffprobe)) {
    r.detail = "ffprobe 不可执行: " + ffprobe;
    return r;
  }

  const int secs = cfg_.probe_timeout_sec > 0 ? cfg_.probe_timeout_sec : 10;
  std::vector<std::string> argv;
  argv.push_back(ffprobe);
  argv.push_back("-v");
  argv.push_back("error");
  // 强制 TCP：UDP 在丢包链路上会"看起来能连上但一帧都收全"
  argv.push_back("-rtsp_transport");
  argv.push_back("tcp");
  argv.push_back("-select_streams");
  argv.push_back("v:0");
  argv.push_back("-count_frames");
  argv.push_back("-show_entries");
  argv.push_back("stream=nb_read_frames");
  argv.push_back("-of");
  argv.push_back("json");
  argv.push_back("-read_intervals");
  argv.push_back("%+" + std::to_string(secs));
  argv.push_back(cfg_.rtsp_url);

  const ProcResult p = RunProcess(argv, (secs + 5) * 1000);

  long long frames = -1;
  if (!p.out.empty()) {
    try {
      const nlohmann::json j = nlohmann::json::parse(p.out);
      if (j.contains("streams") && j["streams"].is_array() &&
          !j["streams"].empty()) {
        const nlohmann::json &s = j["streams"][0];
        if (s.contains("nb_read_frames")) {
          if (s["nb_read_frames"].is_string()) {
            frames = std::atoll(s["nb_read_frames"].get<std::string>().c_str());
          } else if (s["nb_read_frames"].is_number_integer()) {
            frames = s["nb_read_frames"].get<long long>();
          }
        }
      }
    } catch (const std::exception &) {
      frames = -1;  // 落到下面的文本兜底
    }
  }

  if (frames < 0) {
    // ffprobe 版本不同时 json 字段可能缺失；退化为在原始输出里找 nb_read_frames=
    const size_t pos = p.out.find("nb_read_frames=");
    if (pos != std::string::npos) {
      frames = std::atoll(p.out.c_str() + pos + std::strlen("nb_read_frames="));
    }
  }

  if (frames < 0) {
    r.detail = "ffprobe 没能给出 nb_read_frames（exit=" +
               std::to_string(p.exit_code) +
               (p.timed_out ? "，超时被终止" : "") + "）: " + TrimForReport(p.out);
    return r;
  }

  const double fps = static_cast<double>(frames) / static_cast<double>(secs);
  r.fps = static_cast<int>(fps + 0.5);
  r.ok = (r.fps >= cfg_.min_fps);
  r.detail = std::string(r.ok ? "帧率达标" : "帧率不足") + "：" +
             std::to_string(frames) + " 帧 / " + std::to_string(secs) +
             " 秒 = " + std::to_string(r.fps) + " fps（下限 " +
             std::to_string(cfg_.min_fps) + "）";
  if (!p.out.empty() && !r.ok) r.detail += "；stderr: " + TrimForReport(p.out);
  return r;
}

HealthResult HealthChecker::CheckAll() const {
  HealthResult port = CheckPort();
  if (!port.ok) return port;
  HealthResult fps = CheckFps();
  fps.port_alive = true;
  return fps;
}

}  // namespace upgrade
}  // namespace evs
