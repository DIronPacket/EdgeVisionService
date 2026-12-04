#include "service_control.h"

#include <cctype>
#include <cstdlib>

#include "proc_util.h"

namespace evs {
namespace upgrade {
namespace {

std::string Trim(const std::string &s) {
  size_t b = 0;
  size_t e = s.size();
  while (b < e && (s[b] == ' ' || s[b] == '\t' || s[b] == '\n' || s[b] == '\r')) ++b;
  while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\n' ||
                   s[e - 1] == '\r'))
    --e;
  return s.substr(b, e - b);
}

// 子进程输出可能很长（systemctl 失败时会打一屏），报错信息压成一行便于进上报
std::string OneLine(const std::string &s, size_t max_len = 240) {
  std::string t = Trim(s);
  for (size_t i = 0; i < t.size(); ++i) {
    if (t[i] == '\n' || t[i] == '\r' || t[i] == '\t') t[i] = ' ';
  }
  if (t.size() > max_len) t = t.substr(0, max_len) + "…";
  return t;
}

}  // namespace

bool IsSafeUnitName(const std::string &unit) {
  const std::string prefix = "evs-";
  const std::string suffix = ".service";
  if (unit.size() <= prefix.size() + suffix.size()) return false;
  if (unit.compare(0, prefix.size(), prefix) != 0) return false;
  if (unit.compare(unit.size() - suffix.size(), suffix.size(), suffix) != 0)
    return false;
  const size_t name_len = unit.size() - prefix.size() - suffix.size();
  for (size_t i = 0; i < name_len; ++i) {
    const char c = unit[prefix.size() + i];
    const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
    if (!ok) return false;
  }
  return true;
}

ServiceController::ServiceController() {}

ServiceController::ServiceController(const ServiceControlConfig &cfg) : cfg_(cfg) {}

std::string ServiceController::Binary() const {
  if (!cfg_.systemctl_bin.empty()) return cfg_.systemctl_bin;
  return std::string("systemctl");
}

bool ServiceController::Allowed(const std::string &unit, std::string *err) const {
  if (!IsSafeUnitName(unit)) {
    if (err != nullptr)
      *err = "拒绝操作 '" + unit +
             "'：单元名不符合 evs-<name>.service 规则（白名单第一道）";
    return false;
  }
  if (cfg_.allowed_units.empty()) return true;
  for (size_t i = 0; i < cfg_.allowed_units.size(); ++i) {
    if (cfg_.allowed_units[i] == unit) return true;
  }
  if (err != nullptr)
    *err = "拒绝操作 '" + unit + "'：不在 services.allowed 名单里（白名单第二道）";
  return false;
}

bool ServiceController::Stop(const std::string &unit, int timeout_sec,
                             std::string *err) {
  if (!Allowed(unit, err)) return false;
  std::vector<std::string> argv;
  argv.push_back(Binary());
  argv.push_back("stop");
  argv.push_back(unit);
  // systemctl 自己会等 TimeoutStopSec；这里给外圈余量，避免比 systemd 先放弃
  const int wait_sec = (timeout_sec > 0 ? timeout_sec : cfg_.stop_timeout_sec) + 5;
  const ProcResult r = RunProcess(argv, wait_sec * 1000);
  if (!r.started) {
    if (err != nullptr) *err = "fork/exec " + Binary() + " 失败: " + OneLine(r.out);
    return false;
  }
  if (r.exit_code != 0) {
    if (err != nullptr) {
      *err = Binary() + " stop " + unit + " 失败（exit=" +
             std::to_string(r.exit_code) + (r.timed_out ? "，超时被终止" : "") +
             "）: " + OneLine(r.out);
    }
    return false;
  }
  return true;
}

bool ServiceController::Start(const std::string &unit, int timeout_sec,
                              std::string *err) {
  if (!Allowed(unit, err)) return false;
  std::vector<std::string> argv;
  argv.push_back(Binary());
  argv.push_back("start");
  argv.push_back(unit);
  const int wait_sec = (timeout_sec > 0 ? timeout_sec : cfg_.start_timeout_sec) + 10;
  const ProcResult r = RunProcess(argv, wait_sec * 1000);
  if (!r.started) {
    if (err != nullptr) *err = "fork/exec " + Binary() + " 失败: " + OneLine(r.out);
    return false;
  }
  if (r.exit_code != 0) {
    if (err != nullptr) {
      *err = Binary() + " start " + unit + " 失败（exit=" +
             std::to_string(r.exit_code) + (r.timed_out ? "，超时被终止" : "") +
             "）: " + OneLine(r.out);
    }
    return false;
  }
  return true;
}


bool ServiceController::IsActive(const std::string &unit, bool *active,
                                 std::string *err) {
  if (active == nullptr) {
    if (err != nullptr) *err = "IsActive: active 指针为空";
    return false;
  }
  *active = false;
  if (!Allowed(unit, err)) return false;
  std::vector<std::string> argv;
  argv.push_back(Binary());
  argv.push_back("show");
  argv.push_back("-p");
  argv.push_back("ActiveState");
  argv.push_back("--value");
  argv.push_back(unit);
  const ProcResult r = RunProcess(argv, 10000);
  if (!r.started) {
    if (err != nullptr) *err = "fork/exec " + Binary() + " 失败: " + OneLine(r.out);
    return false;
  }
  if (r.exit_code != 0) {
    if (err != nullptr) {
      *err = Binary() + " show ActiveState " + unit + " 失败（exit=" +
             std::to_string(r.exit_code) + "）: " + OneLine(r.out);
    }
    return false;
  }
  const std::string state = Trim(r.out);
  *active = (state == "active");
  return true;
}

bool ServiceController::Restarts(const std::string &unit, int *n,
                                 std::string *err) {
  if (n == nullptr) {
    if (err != nullptr) *err = "Restarts: n 指针为空";
    return false;
  }
  *n = -1;
  if (!Allowed(unit, err)) return false;
  std::vector<std::string> argv;
  argv.push_back(Binary());
  argv.push_back("show");
  argv.push_back("-p");
  argv.push_back("NRestarts");
  argv.push_back("--value");
  argv.push_back(unit);
  const ProcResult r = RunProcess(argv, 10000);
  if (!r.started || r.exit_code != 0) {
    if (err != nullptr)
      *err = Binary() + " show NRestarts " + unit + " 失败: " + OneLine(r.out);
    return false;
  }
  const std::string text = Trim(r.out);
  if (text.empty()) {
    if (err != nullptr) *err = "NRestarts 输出为空: " + unit;
    return false;
  }
  char *endp = nullptr;
  const long v = std::strtol(text.c_str(), &endp, 10);
  if (endp == text.c_str()) {
    if (err != nullptr) *err = "NRestarts 不是数字: '" + text + "'";
    return false;
  }
  *n = static_cast<int>(v);
  return true;
}

bool ServiceController::StopAll(const std::vector<std::string> &units,
                                int timeout_sec, std::string *err) {
  std::vector<std::string> stopped;
  for (size_t i = units.size(); i > 0; --i) {
    const std::string &unit = units[i - 1];
    std::string e;
    if (Stop(unit, timeout_sec, &e)) {
      stopped.push_back(unit);
      continue;
    }
    // ---- 失败反补：把已经停掉的按正序起回来，绝不留下半停状态 ----
    std::string compensate;
    for (size_t k = 0; k < stopped.size(); ++k) {
      std::string ce;
      if (!Start(stopped[k], cfg_.start_timeout_sec, &ce))
        compensate += " [" + stopped[k] + " 起回失败: " + ce + "]";
    }
    if (err != nullptr) {
      *err = e + "（已回滚停服动作" +
             (compensate.empty() ? std::string("，全部起回成功）")
                                 : ("，但有失败：" + compensate + "）"));
    }
    return false;
  }
  return true;
}

bool ServiceController::StartAll(const std::vector<std::string> &units,
                                 int timeout_sec, std::string *err) {
  std::vector<std::string> started;
  for (size_t i = 0; i < units.size(); ++i) {
    const std::string &unit = units[i];
    std::string e;
    if (Start(unit, timeout_sec, &e)) {
      started.push_back(unit);
      continue;
    }
    std::string compensate;
    for (size_t k = started.size(); k > 0; --k) {
      std::string ce;
      if (!Stop(started[k - 1], cfg_.stop_timeout_sec, &ce))
        compensate += " [" + started[k - 1] + " 停回失败: " + ce + "]";
    }
    if (err != nullptr) {
      *err = e + "（已回滚启服动作" +
             (compensate.empty() ? std::string("，全部停回成功）")
                                 : ("，但有失败：" + compensate + "）"));
    }
    return false;
  }
  return true;
}

}  // namespace upgrade
}  // namespace evs
