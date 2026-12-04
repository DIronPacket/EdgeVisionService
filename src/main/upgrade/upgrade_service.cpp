// ============================================================
// evs_upgrade 的编排层（状态机 + 事件上报 + 槽位操作）
//
// 分层（与 DESIGN_UPGRADE §4.3 一致）：
//   main_upgrade.cpp   → 只做 argv / 崩溃 handler / 调 Run()
//   upgrade_service.*  → 本文件：状态机推进、事件上报、持久化、命令分发
//   src/upgrade/*      → 无状态工具库（清单 / 验签 / 取数 / 槽位 / 健康检查）
//
// 状态机（§6.1）：
//   IDLE → CHECKING → DOWNLOADING → VERIFYING → STAGING → ACTIVATING
//        → HEALTH_CHECKING → COMMITTED → IDLE
//   任一步失败 → FAILED；切换后不健康 → ROLLING_BACK
//
// 边界（2026-12-04 起 P2/P3 已补齐，不再是骨架）：
//   已实现：检查（取清单/验签/兼容性判定）、下载（断点续传/重试/水位）、
//           校验 size_bytes + payload_sha256、解包（tar 两跳 + 非普通文件拒绝）、
//           逐文件 sha256/mode/白名单校验、晋升到 releases/、清理旧版本、
//           多服务事务停起（逆序停 + 失败反补）、槽位原子切换、状态原子持久化、
//           健康检查（TCP 探活 + ffprobe 帧率）、命令分发、事件上报、
//           boot_count 计数、本地验签子命令、升级后延迟重启自身
//   仍未做：abi_stamp 的强校验默认未开（abi.require_stamp=false，存量布局没有
//           abi.json）；配置仍未外置到 data_root/config；真实掉电轮换恢复未演练
//   已实现（M3，2026-12-04）：单组件升级的组合式 release（组件包只装自己、
//           其余组件从 previous 硬链接组合）、abi_stamp 门禁（导出符号 + 公开头 +
//           proto_ver）、设备侧依赖闭包检查（E_DEPS，自读 ELF 不依赖 binutils）
// ============================================================

#include "upgrade_service.h"

#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include <deque>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

#include <sys/stat.h>

#include <json.hpp>

#include "abi_stamp.h"
#include "comm_manager.h"
#include "comm_types.h"
#include "crash_handler.h"
#include "fetcher.h"
#include "health_check.h"
#include "manifest.h"
#include "proc_util.h"
#include "service_control.h"
#include "slot_manager.h"
#include "upgrade_types.h"
#include "verifier.h"

namespace evs {
namespace upgrade_service {

namespace {

namespace up = evs::upgrade;

volatile sig_atomic_t g_run = 1;

void OnSignal(int sig) {
  (void)sig;
  g_run = 0;
}

void Log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void Log(const char *fmt, ...) {
  std::printf("[upgrade] ");
  va_list ap;
  va_start(ap, fmt);
  std::vprintf(fmt, ap);
  va_end(ap);
  std::printf("\n");
  std::fflush(stdout);
}

// 前置声明：Run() 会在读配置之前调用它（纯计算动作，见定义处注释）
int RunGenAbiStamp(const Options &opt);

// 取路径最后一段（包文件名用；不含目录）
std::string BaseName(const std::string &path) {
  const size_t pos = path.find_last_of('/');
  return pos == std::string::npos ? path : path.substr(pos + 1);
}

// 配置（config/upgrade.json，字段见 §10.2）
struct UpgradeConfig {
  up::SlotConfig slot;      // install_root / data_root / keep_versions / free_space_min_mb
  up::FetchConfig source;   // source.*
  up::HealthConfig health;  // health.*
  std::string manifest_name = "manifest.json";
  std::string signature_name = "manifest.sig";
  std::string public_key = "/etc/evs/ota_ed25519.pub";
  bool allow_downgrade = false;
  std::string hw = "rk3588";
  std::string abi;              // 空 = 不校验 ABI（开发机调试用）
  int boot_count_max = 3;
  std::string media_unit = "evs-media.service";
  // ---- 多服务事务（M2 新增，§7.3）----
  // service_units 是**启动顺序**（第一项先起）；停服按它的逆序做。
  // 为什么要顺序：comm 依赖 media 的流、upgrade 依赖 comm 的通道，逆序停才不会
  // 让「停了一半」的中间态被上游踩到（旧实现只停 media，comm 留在原地空转）。
  // 空 = 用 media_unit 单元素（向后兼容老配置）。
  std::vector<std::string> service_units;
  int stop_timeout_sec = 8;    // 单服务停服超时（systemd TimeoutStopSec + 余量）
  int start_timeout_sec = 8;   // 单服务启动超时
  bool restart_self = false;   // 升级完是否重启自己（整包会换掉 evs_upgrade 二进制）

  // ---- 单组件升级（M3，§12.3）----
  // components：release 里允许出现的组件目录**全集**。组合式 release 的
  //   「其余组件从上一版本硬链接」就是按这个列表逐个补的，所以它必须和
  //   install.sh layout 拼出来的目录结构一致（media/comm/upgrade）。
  std::vector<std::string> components;
  // own_lib_prefixes：哪些 NEEDED 名算「我们自己的库」（E_DEPS 只判这些）。
  //   系统库（libc/libstdc++/libcurl…）由 rootfs 保证，不在判据内。
  std::vector<std::string> own_lib_prefixes;
  // platform_lib_dirs：平台基线库目录（第三方 .so，如 install/<hw>/lib）。
  //   组件闭包只装自研 .so，第三方库仍由这里提供 —— 闭包检查必须把它算进可用集。
  std::vector<std::string> platform_lib_dirs;
  // require_stamp：缺 abi.json 是否算失败。默认 false（存量布局还没有 abi.json），
  //   产线/出厂配置打开它才是「真的门禁」。
  bool require_abi_stamp = false;

  // comm.*：protocol=mqtt 才建通道；none = 只打印不联网（离线调试/冒烟）
  std::string protocol = "mqtt";
  std::string channel_name = "upgrade";
  std::string host = "127.0.0.1";
  int port = 1883;
  std::string client_id = "evs-upgrade";
  std::string sub_topic = "evs/v1/upgrade/cmd/#";
  std::string pub_prefix = "evs/v1/upgrade/evt/";
  std::string config_path;
};

// ---------- 字段读取（类型不符就当没写，不抛异常；与 main_comm.cpp 同一写法）----------

void ReadString(const nlohmann::json &o, const char *key, std::string *dst) {
  if (o.is_object() && o.contains(key) && o[key].is_string())
    *dst = o[key].get<std::string>();
}

void ReadInt(const nlohmann::json &o, const char *key, int *dst) {
  if (o.is_object() && o.contains(key) && o[key].is_number_integer())
    *dst = o[key].get<int>();
}

// 字符串数组：忽略非字符串元素（配置写错不要整条升级卡死，但元素顺序保留）
void ReadStringArray(const nlohmann::json &o, const char *key,
                     std::vector<std::string> *dst) {
  if (!o.is_object() || !o.contains(key) || !o[key].is_array()) return;
  dst->clear();
  const nlohmann::json &arr = o[key];
  for (size_t i = 0; i < arr.size(); ++i) {
    if (arr[i].is_string())
      dst->push_back(arr[i].get<std::string>());
  }
}

void ReadBool(const nlohmann::json &o, const char *key, bool *dst) {
  if (o.is_object() && o.contains(key) && o[key].is_boolean())
    *dst = o[key].get<bool>();
}

std::vector<std::string> CandidatePaths(const std::string &explicit_path) {
  std::vector<std::string> paths;
  if (!explicit_path.empty()) {
    paths.push_back(explicit_path);
    return paths;
  }
  paths.push_back("config/upgrade.json");
  paths.push_back("../config/upgrade.json");
  return paths;
}

// 读配置。**不提供「用内置默认值静默启动」**（§10.2 末尾）：升级进程参数错了
// 比不启动更危险 —— 默认值可能把 releases 指到错误位置。
bool LoadConfig(const std::string &path, UpgradeConfig *cfg, std::string *err) {
  std::ifstream ifs(path.c_str());
  if (!ifs.is_open()) {
    *err = "配置文件打不开: " + path;
    return false;
  }
  std::ostringstream oss;
  oss << ifs.rdbuf();

  nlohmann::json root;
  try {
    root = nlohmann::json::parse(oss.str());
  } catch (const std::exception &e) {
    *err = path + " JSON 语法错误: " + e.what();
    return false;
  }
  if (!root.is_object()) {
    *err = path + " 根节点必须是对象";
    return false;
  }

  cfg->config_path = path;

  ReadString(root, "install_root", &cfg->slot.install_root);
  ReadString(root, "data_root", &cfg->slot.data_root);

  if (root.contains("release") && root["release"].is_object()) {
    const nlohmann::json &r = root["release"];
    ReadInt(r, "keep_versions", &cfg->slot.keep_versions);
    ReadInt(r, "free_space_min_mb", &cfg->slot.free_space_min_mb);
  }

  if (root.contains("source") && root["source"].is_object()) {
    const nlohmann::json &s = root["source"];
    ReadString(s, "type", &cfg->source.type);
    ReadString(s, "base_url", &cfg->source.base_url);
    ReadString(s, "manifest_name", &cfg->manifest_name);
    ReadString(s, "signature_name", &cfg->signature_name);
    ReadString(s, "curl_bin", &cfg->source.curl_bin);
    ReadInt(s, "timeout_sec", &cfg->source.timeout_sec);
    ReadInt(s, "retry", &cfg->source.retry);
  }

  if (root.contains("verify") && root["verify"].is_object()) {
    ReadString(root["verify"], "public_key", &cfg->public_key);
    ReadBool(root["verify"], "allow_downgrade", &cfg->allow_downgrade);
  }

  if (root.contains("target") && root["target"].is_object()) {
    ReadString(root["target"], "hw", &cfg->hw);
    ReadString(root["target"], "abi", &cfg->abi);
  }

  if (root.contains("health") && root["health"].is_object()) {
    const nlohmann::json &h = root["health"];
    ReadString(h, "rtsp_url", &cfg->health.rtsp_url);
    ReadString(h, "ffprobe_path", &cfg->health.ffprobe_path);
    ReadInt(h, "probe_timeout_sec", &cfg->health.probe_timeout_sec);
    ReadInt(h, "min_fps", &cfg->health.min_fps);
    ReadInt(h, "stable_sec", &cfg->health.stable_sec);
  }

  if (root.contains("rollback") && root["rollback"].is_object())
    ReadInt(root["rollback"], "boot_count_max", &cfg->boot_count_max);

  if (root.contains("services") && root["services"].is_object()) {
    const nlohmann::json &s = root["services"];
    ReadString(s, "media", &cfg->media_unit);
    ReadString(s, "systemctl_bin", &cfg->slot.systemctl_bin);
    ReadString(s, "tar_bin", &cfg->slot.tar_bin);
    ReadStringArray(s, "units", &cfg->service_units);
    ReadStringArray(s, "allowed", &cfg->slot.allowed_units);
    ReadInt(s, "stop_timeout_sec", &cfg->stop_timeout_sec);
    ReadInt(s, "start_timeout_sec", &cfg->start_timeout_sec);
    ReadBool(s, "restart_self", &cfg->restart_self);
    // ---- M3 单组件升级 ----
    ReadStringArray(s, "components", &cfg->components);
    ReadStringArray(s, "own_lib_prefixes", &cfg->own_lib_prefixes);
    ReadStringArray(s, "platform_lib_dirs", &cfg->platform_lib_dirs);
    if (s.contains("abi") && s["abi"].is_object())
      ReadBool(s["abi"], "require_stamp", &cfg->require_abi_stamp);
  }

  if (root.contains("comm") && root["comm"].is_object()) {
    const nlohmann::json &c = root["comm"];
    ReadString(c, "protocol", &cfg->protocol);
    ReadString(c, "channel_name", &cfg->channel_name);
    ReadString(c, "host", &cfg->host);
    ReadInt(c, "port", &cfg->port);
    ReadString(c, "client_id", &cfg->client_id);
    ReadString(c, "sub_topic", &cfg->sub_topic);
    ReadString(c, "pub_topic", &cfg->pub_prefix);
  }

  // ---------- 校验：缺项直接拒绝启动 ----------
  if (cfg->slot.install_root.empty() || cfg->slot.data_root.empty()) {
    *err = "install_root / data_root 不能为空";
    return false;
  }
  if (cfg->slot.install_root == cfg->slot.data_root) {
    *err = "install_root 与 data_root 不能是同一个目录";
    return false;
  }
  if (cfg->source.type != "file" && cfg->source.type != "http") {
    *err = "source.type 只支持 file / http，实际 '" + cfg->source.type + "'";
    return false;
  }
  if (cfg->source.base_url.empty()) {
    *err = "source.base_url 为空（清单与包都在它下面）";
    return false;
  }
  if (cfg->source.timeout_sec <= 0) cfg->source.timeout_sec = 30;
  if (cfg->source.retry <= 0) cfg->source.retry = 1;
  if (cfg->public_key.empty()) {
    *err = "verify.public_key 为空：没有公钥就拒绝一切升级（不允许跳过验签）";
    return false;
  }
  if (cfg->protocol != "mqtt" && cfg->protocol != "none") {
    *err = "comm.protocol 只支持 mqtt / none（evt 子主题依赖 MQTT），实际 '" +
           cfg->protocol + "'";
    return false;
  }
  if (cfg->protocol == "mqtt" &&
      (cfg->sub_topic.empty() || cfg->pub_prefix.empty())) {
    *err = "comm.sub_topic / comm.pub_topic 不能为空";
    return false;
  }
  if (cfg->boot_count_max <= 0) cfg->boot_count_max = 3;
  if (cfg->slot.keep_versions <= 0) cfg->slot.keep_versions = 2;

  // ---- 服务清单归一化（M2）：units 为空就退化成 media 单服务（老配置兼容）----
  if (cfg->service_units.empty() && !cfg->media_unit.empty())
    cfg->service_units.push_back(cfg->media_unit);
  if (cfg->service_units.empty()) {
    *err = "services.units / services.media 都为空：不知道该停起哪些服务，拒绝启动";
    return false;
  }
  for (size_t i = 0; i < cfg->service_units.size(); ++i) {
    if (!up::IsSafeUnitName(cfg->service_units[i])) {
      *err = "services.units 里有非法单元名 '" + cfg->service_units[i] +
             "'（只允许 evs-<name>.service；防止配置被改成能操作系统单元）";
      return false;
    }
  }
  // 白名单为空 → 用 units 自身兜底：能停的只允许是我们自己列出来的这几个
  if (cfg->slot.allowed_units.empty()) cfg->slot.allowed_units = cfg->service_units;
  if (cfg->stop_timeout_sec <= 0) cfg->stop_timeout_sec = 8;
  if (cfg->start_timeout_sec <= 0) cfg->start_timeout_sec = 8;

  // ---- 组件清单归一化（M3）：缺省 = 出厂布局的那三个组件 ----
  if (cfg->components.empty()) {
    cfg->components.push_back("media");
    cfg->components.push_back("comm");
    cfg->components.push_back("upgrade");
  }
  for (size_t i = 0; i < cfg->components.size(); ++i) {
    if (!up::IsSafeComponentName(cfg->components[i])) {
      *err = "services.components 里有非法组件名 '" + cfg->components[i] +
             "'（只允许小写字母/数字/下划线；组件名会被拼进 releases/<ver>/）";
      return false;
    }
  }
  // 自研库前缀缺省值 = 本仓库 out/lib 里那 10 个 .so 的名字主干。
  // 不写死成「所有 NEEDED 都查」：那样系统库（libc 等）全都要在 release 里找到，
  // 检查会永远失败；写死在代码里又没法给不同产品线裁剪，所以只做**缺省值**。
  if (cfg->own_lib_prefixes.empty()) {
    const char *const kDefaultOwnLibs[] = {
        "libcapture",       "libcomm_api",   "libcommon_api", "libdecoder",
        "libencoder",       "libframe_pool_api", "libosd_api", "libpipeline_api",
        "librtsp",          "libupgrade_api",
    };
    for (size_t i = 0; i < sizeof(kDefaultOwnLibs) / sizeof(kDefaultOwnLibs[0]); ++i)
      cfg->own_lib_prefixes.push_back(kDefaultOwnLibs[i]);
  }

  // 取数临时文件落在 data_root 下（而不是 /tmp）：PrivateTmp=yes 时 /tmp 与宿主
  // 隔离，把几十 MB 的 .part 放 /tmp 等于白占一份空间（§8.2）
  cfg->source.tmp_dir = cfg->slot.data_root + "/ota/download";
  return true;
}


// 事件上报（§9.1 的三个 evt 子主题）。
//
// 为什么一条主题一条通道：MqttComm 的发布主题是**通道级**配置（topic_pub），
// 不能按消息指定 topic；三个 evt 子主题就只能三条发布通道。
// protocol=none 时不建通道、只打印 —— 离线调试与冒烟测试用的就是这条路。
class EventBus {
 public:
  EventBus() : mgr_(nullptr), enabled_(false) {}

  // 必须在设置收包回调**之后**调用（SetReceiveCallback 只对之后 Create 的对象生效）
  bool Init(const UpgradeConfig &cfg) {
    pub_prefix_ = cfg.pub_prefix;
    channel_name_ = cfg.channel_name;
    if (cfg.protocol == "none") {
      Log("事件上报：protocol=none → 只打印不联网（离线模式）");
      return true;
    }

    mgr_ = &evs::comm::CommManager::getInstance();
    evs::comm::CommConfig base;
    base.type = evs::comm::CommType::kMqtt;
    base.role = evs::comm::CommRole::kClient;
    base.host = cfg.host;
    base.port = cfg.port;
    base.keepalive_sec = 30;
    base.reconnect_delay_ms = 1000;
    base.recv_timeout_ms = 200;

    // ① 命令通道：订阅 cmd/#，顺带作为 progress 的发布通道（省一条连接）
    evs::comm::CommConfig cmd = base;
    cmd.name = cfg.channel_name;
    cmd.role = evs::comm::CommRole::kServer;  // MQTT 的 server = 订阅端角色
    cmd.topic = cfg.sub_topic;
    cmd.topic_pub = cfg.pub_prefix + "progress";
    cmd.client_id = cfg.client_id;
    if (mgr_->Create(cmd) == nullptr) {
      Log("命令通道创建失败（降级为只打印）: %s", mgr_->last_error().c_str());
      return false;
    }

    // ② done ③ failed：只发布
    const char *kEvtTail[] = {"done", "failed"};
    for (size_t i = 0; i < sizeof(kEvtTail) / sizeof(kEvtTail[0]); ++i) {
      evs::comm::CommConfig pub = base;
      pub.name = cfg.channel_name + "-" + kEvtTail[i];
      pub.topic = cfg.pub_prefix + kEvtTail[i];
      pub.topic_pub = pub.topic;
      pub.client_id = cfg.client_id + "-" + kEvtTail[i];
      if (mgr_->Create(pub) == nullptr) {
        Log("evt/%s 通道创建失败（降级为只打印）: %s", kEvtTail[i],
            mgr_->last_error().c_str());
        return false;
      }
    }
    enabled_ = true;
    return true;
  }

  bool Start() {
    if (!enabled_) return true;
    if (!mgr_->StartAll()) {
      Log("部分通道启动失败: %s（后续上报会失败，但不影响升级流程）",
          mgr_->last_error().c_str());
      return false;
    }
    return true;
  }

  void Stop() {
    if (enabled_ && mgr_ != nullptr) mgr_->StopAll();
  }

  // evt = "progress" / "done" / "failed"（§9.1 的三个子主题）
  void Publish(const std::string &evt, nlohmann::json body) const {
    body["v"] = 1;
    body["ts"] = up::NowMs();
    body["src"] = "upgrade";
    const std::string text = body.dump();
    Log("evt/%s %s", evt.c_str(), text.c_str());
    if (!enabled_ || mgr_ == nullptr) return;
    evs::comm::CommBase *leaf = mgr_->Find(ChannelNameOf(evt));
    if (leaf == nullptr) return;
    if (!leaf->SendText(text))
      Log("上报 evt/%s 失败: %s", evt.c_str(), leaf->last_error().c_str());
  }

 private:
  std::string ChannelNameOf(const std::string &evt) const {
    if (evt == "progress") return channel_name_;
    return channel_name_ + "-" + evt;
  }

  evs::comm::CommManager *mgr_;
  bool enabled_;
  std::string channel_name_;
  std::string pub_prefix_;
};


// 升级会话：一次进程生命周期内的全部状态与动作。
//
// 线程模型（与 comm_api 的收包回调约束一致，见 comm_manager.h 注释）：
//   - 状态机 / 槽位操作只在**主线程**（RunOnce/RunDaemon 所在线程）执行；
//   - 收包回调跑在 MQTT 接收线程里 → **只把命令塞进队列**，
//     绝不在回调里碰磁盘、碰槽位、调 Stop（会在自己线程 join 自己）。
class Session {
 public:
  explicit Session(const UpgradeConfig &cfg);

  bool Init();  // EnsureLayout + 读状态文件 + 读 current
  int RunOnce(CliAction action, const Options &opt);
  int RunDaemon(const Options &opt);

 private:
  struct Command {
    std::string action;   // check / download / apply / rollback
    std::string url;      // 可选的显式包地址
    std::string reason;   // 回滚原因
    bool force = false;   // force:true 时允许从恢复模式/失败态继续
  };

  // 收包（MQTT 接收线程）：只入队
  void OnFrame(const std::string &channel, const evs::comm::CommFrame &frame);
  void DrainCommands();
  void HandleCommand(const Command &cmd);
  bool Busy() const;

  // 状态机动作
  bool DoCheck(std::string *new_version, up::Manifest *out);
  bool DoDownload(const std::string &pkg_url);
  bool DoApply();
  bool DoRollback(const std::string &reason, up::ErrorCode cause);
  bool OnMediaStarted();
  bool VerifyLocal(const std::string &manifest_path,
                   const std::string &sig_path);
  void PrintStatus() const;

  // 状态推进与上报
  void EnterPhase(up::Phase phase, int percent = -1);
  bool Fail(up::ErrorCode code, const std::string &message);
  void PublishProgress() const;
  void PublishDone(bool up_to_date, long long duration_ms) const;
  void PublishFailed(up::Phase phase, const std::string &code,
                     bool rolled_back, const std::string &message) const;
  void AppendAudit(const char *action, const char *result) const;

  // ---- 多服务事务（M2，§7.3）----
  // StopServices：按 service_units 的**逆序**停（comm 先于 media，upgrade 自己不动）；
  //               任一失败由 ServiceController 自动把已停的起回来。
  // StartServices：按正序起；失败自动把已起的停回去。
  bool StopServices(std::string *err);
  bool StartServices(std::string *err);
  // 整包升级会换掉 evs_upgrade 自己的二进制 → COMMIT 后用 --no-block 让 systemd
  // 重启自己。**不能用阻塞 restart**：systemctl 等的是"我们退出"，我们等的是
  // systemctl 返回，必然互相等到超时。
  void RestartSelfDeferred();

  UpgradeConfig cfg_;
  up::SlotManager slots_;
  up::ServiceController svc_;
  up::Fetcher fetcher_;
  EventBus bus_;
  up::UpgradeState state_;
  up::Manifest manifest_;
  std::string current_version_;
  std::string from_version_;
  std::string pkg_path_;
  std::string pkg_url_override_;   // cmd 里带的显式包地址（空 = 按 §5.1 命名推导）
  bool persistence_ok_;
  bool dry_run_;
  long long action_start_ms_;

  std::mutex cmd_mutex_;
  std::deque<Command> cmds_;
};

Session::Session(const UpgradeConfig &cfg)
    : cfg_(cfg),
      slots_(cfg.slot),
      fetcher_(cfg.source),
      persistence_ok_(false),
      dry_run_(false),
      action_start_ms_(0) {
  // systemctl 的三条策略（二进制 / 白名单 / 超时）都来自 cfg_.slot，
  // 与 SlotManager::ControlService 共用同一份配置，避免两处口径不一致。
  up::ServiceControlConfig sc;
  sc.systemctl_bin = cfg.slot.systemctl_bin;
  sc.allowed_units = cfg.slot.allowed_units;
  sc.stop_timeout_sec = cfg.stop_timeout_sec;
  sc.start_timeout_sec = cfg.start_timeout_sec;
  svc_.set_config(sc);
}

bool Session::StopServices(std::string *err) {
  if (cfg_.service_units.empty()) {
    if (err != nullptr) *err = "services.units 为空（配置归一化失败？）";
    return false;
  }
  return svc_.StopAll(cfg_.service_units, cfg_.stop_timeout_sec, err);
}

bool Session::StartServices(std::string *err) {
  if (cfg_.service_units.empty()) {
    if (err != nullptr) *err = "services.units 为空（配置归一化失败？）";
    return false;
  }
  return svc_.StartAll(cfg_.service_units, cfg_.start_timeout_sec, err);
}

void Session::RestartSelfDeferred() {
  // 只重启"我们自己"这个单元。如果不是由 systemd 拉起的（手工调试），
  // systemctl 会返回 "Unit evs-upgrade.service not loaded"，此时只打日志不失败 ——
  // 用手工方式跑升级不应该因为"没法重启自己"被判定为升级失败。
  std::vector<std::string> argv;
  argv.push_back(svc_.config().systemctl_bin.empty()
                     ? std::string("systemctl")
                     : svc_.config().systemctl_bin);
  argv.push_back("restart");
  argv.push_back("--no-block");
  argv.push_back("evs-upgrade.service");
  const up::ProcResult r = up::RunProcess(argv, 10 * 1000);
  if (!r.started || r.exit_code != 0) {
    Log("重启自身未成功（非致命，新二进制下次启动生效）: exit=%d %s",
        r.exit_code, r.out.c_str());
    return;
  }
  Log("已请求 systemd 重启 evs-upgrade.service（--no-block，新版本下次启动生效）");
}

bool Session::Init() {
  std::string err;
  if (!slots_.EnsureLayout(&err)) {
    // 非 root / 只读根文件系统时会走到这里。**不退出**：检查/下载/验签这些
    // 「不改线上」的动作仍然有意义，只是状态不落盘（掉电恢复能力降级）。
    Log("目录布局不完整（%s）→ 状态将不持久化", err.c_str());
    persistence_ok_ = false;
  } else {
    persistence_ok_ = true;
  }

  std::string ver;
  std::string rerr;
  if (!slots_.ReadCurrentVersion(&ver, &rerr)) {
    Log("读 current 失败: %s", rerr.c_str());
  }
  current_version_ = ver;
  from_version_ = ver;

  if (persistence_ok_) {
    std::string serr;
    if (!slots_.ReadState(&state_, &serr)) {
      Log("状态文件损坏（按 IDLE 处理）: %s", serr.c_str());
      state_ = up::UpgradeState();
    }
  }

  Log("install_root=%s data_root=%s", cfg_.slot.install_root.c_str(),
      cfg_.slot.data_root.c_str());
  Log("current=%s（previous 见 --status）",
      current_version_.empty() ? "<无>" : current_version_.c_str());
  Log("source=%s:%s（retry=%d timeout=%ds）", cfg_.source.type.c_str(),
      cfg_.source.base_url.c_str(), cfg_.source.retry, cfg_.source.timeout_sec);
  Log("OpenSSL 编译期=%s / 运行期=%s（两者不一致说明头库错配，见 §11.2）",
      up::OpenSslCompileTimeVersion(), up::OpenSslRuntimeVersion());
  return true;
}

// ------------------------------------------------------------------
// 状态推进与上报
// ------------------------------------------------------------------

void Session::EnterPhase(up::Phase phase, int percent) {
  if (phase == up::Phase::kChecking) {
    // 新的一次尝试：先清掉上一次的失败痕迹，否则会出现「成功了还挂着 E_SIG」
    state_.code.clear();
    state_.message.clear();
    state_.boot_count = 0;
  }
  const up::Phase previous = state_.phase;
  state_.phase = phase;
  if (percent >= 0) state_.percent = percent;
  state_.updated_at_ms = up::NowMs();
  if (state_.from.empty()) state_.from = current_version_;

  // 崩溃报告里带上升级阶段（§4.4）：崩在 STAGING 和崩在 IDLE 处理方式完全不同
  evs::common::SetCrashTag("upgrade_phase", up::ToString(phase));

  if (persistence_ok_) {
    std::string err;
    if (!slots_.WriteState(state_, &err))
      Log("写状态失败（继续执行，但掉电后无法恢复）: %s", err.c_str());
  }
  if (phase != previous && phase != up::Phase::kIdle)
    Log("阶段 %s → %s", up::ToString(previous), up::ToString(phase));
  if (phase != up::Phase::kIdle) PublishProgress();
}

bool Session::Fail(up::ErrorCode code, const std::string &message) {
  const up::Phase failed_at = state_.phase;
  state_.phase = up::Phase::kFailed;
  state_.code = up::ToString(code);
  state_.message = message;
  state_.updated_at_ms = up::NowMs();
  if (persistence_ok_) {
    std::string err;
    if (!slots_.WriteState(state_, &err)) Log("写失败态失败: %s", err.c_str());
  }
  Log("失败于 %s：%s（%s）", up::ToString(failed_at), state_.code.c_str(),
      message.c_str());
  PublishFailed(failed_at, state_.code, false, message);
  AppendAudit("upgrade", "failed");
  return false;
}

void Session::PublishProgress() const {
  nlohmann::json j;
  j["phase"] = up::PhaseToPayload(state_.phase);
  j["from"] = state_.from;
  j["to"] = state_.to;
  // percent 只在下载/解包阶段有意义（§9.2 字段规则）
  if (state_.phase == up::Phase::kDownloading ||
      state_.phase == up::Phase::kStaging)
    j["percent"] = state_.percent;
  bus_.Publish("progress", j);
}

void Session::PublishDone(bool up_to_date, long long duration_ms) const {
  nlohmann::json j;
  j["result"] = up_to_date ? "up-to-date" : "done";
  j["from"] = state_.from;
  j["to"] = up_to_date ? state_.from : state_.to;
  j["duration_ms"] = duration_ms;
  bus_.Publish("done", j);
}

void Session::PublishFailed(up::Phase phase, const std::string &code,
                            bool rolled_back, const std::string &message) const {
  nlohmann::json j;
  j["result"] = "failed";
  j["phase"] = up::PhaseToPayload(phase);
  j["code"] = code;
  j["rolled_back"] = rolled_back;
  j["message"] = message;
  j["from"] = state_.from;
  j["to"] = state_.to;
  bus_.Publish("failed", j);
}

// 审计日志（§8.3）：每次升级**结果**一行 JSON；临时错误只进 stdout，不进审计
void Session::AppendAudit(const char *action, const char *result) const {
  if (!persistence_ok_) return;
  std::string mkerr;
  if (!up::MakeDirs(slots_.logs_dir(), &mkerr)) return;

  nlohmann::json j;
  j["ts"] = up::NowMs();
  j["action"] = action;
  j["from"] = state_.from;
  j["to"] = state_.to;
  j["phase"] = up::PhaseToPayload(state_.phase);
  j["result"] = result;
  j["code"] = state_.code;
  j["size"] = manifest_.size_bytes;
  j["duration_ms"] = action_start_ms_ > 0 ? (up::NowMs() - action_start_ms_) : 0;
  j["operator"] = "local";  // 云侧下发的 operator 由 cmd 带，P2 补

  const std::string path = slots_.logs_dir() + "/upgrade.log";
  std::ofstream ofs(path.c_str(), std::ios::out | std::ios::app);
  if (!ofs.is_open()) {
    Log("审计日志写不进去: %s", path.c_str());
    return;
  }
  ofs << j.dump() << "\n";
}

// 是否已有升级在进行（§8.1「并发升级」一行；当前串行执行，留给 P2 异步下载）
bool Session::Busy() const {
  switch (state_.phase) {
    case up::Phase::kChecking:
    case up::Phase::kDownloading:
    case up::Phase::kVerifying:
    case up::Phase::kStaging:
    case up::Phase::kActivating:
    case up::Phase::kHealthChecking:
    case up::Phase::kRollingBack:
      return true;
    default:
      return false;
  }
}

// ------------------------------------------------------------------
// CHECKING：拉清单 → 验签 → 解析 → 兼容性/防降级（§6.2 第一行）
//
// 顺序不能换：**先验签、后解析**。清单没通过签名之前，里面的 version / path
// 都不能作为决策依据（§5.4 规则一）。
// ------------------------------------------------------------------
bool Session::DoCheck(std::string *new_version, up::Manifest *out) {
  if (new_version != nullptr) new_version->clear();
  if (action_start_ms_ == 0) action_start_ms_ = up::NowMs();
  // 上报的 from/to 必须反映**设备真实状态**：state_ 是从磁盘恢复的，上一轮（哪怕失败）
  // 遗留的 from/to 可能是几个版本之前的值。不校正的话，一次「组件版本判重」收尾会上报
  // from=0.9.0/to=0.9.0，而设备其实早就装在 1.00.00.201001 上了 —— 云端据此做的判断全错。
  // to 在解析清单之前是未知的，清空比留着上一轮的旧目标诚实。
  // 放在 EnterPhase 之前：阶段切换里就会 PublishProgress，赶在那之前校正。
  if (!current_version_.empty() && state_.from != current_version_)
    state_.from = current_version_;
  state_.to.clear();
  EnterPhase(up::Phase::kChecking);

  // ① 取清单（原样字节；验签用的就是这串字节，所以不能先 parse 再序列化）
  std::string text;
  up::ErrorCode code = up::ErrorCode::kNone;
  std::string err;
  if (!fetcher_.FetchToString(cfg_.manifest_name, &text, &code, &err))
    return Fail(code, "取清单失败: " + err);

  // ② 取签名 + 验签
  std::string sig;
  if (!fetcher_.FetchToString(cfg_.signature_name, &sig, &code, &err))
    return Fail(up::ErrorCode::kSig, "取签名失败: " + err);
  if (!up::VerifyEd25519(cfg_.public_key, text, sig, &err))
    return Fail(up::ErrorCode::kSig, "清单验签失败: " + err);
  Log("清单验签通过（公钥 %s）", cfg_.public_key.c_str());

  // ③ 解析 + 字段校验
  up::Manifest m;
  if (!up::ParseManifest(text, &m, &code, &err))
    return Fail(code, "清单不合法: " + err);

  // ④ 兼容性 / 防降级（§5.5）
  up::ManifestContext ctx;
  ctx.current_version = current_version_;
  ctx.hw = cfg_.hw;
  ctx.abi = cfg_.abi;
  ctx.allow_downgrade = cfg_.allow_downgrade;
  // 单组件包：把设备上**已装的同组件版本**塞进上下文，CheckManifest 才有依据判重。
  // 读不到（老包的 abi.json 没有 version）只是「无从判定」，留空即退化成只按整包版本判。
  if (m.kind == "component" && !current_version_.empty()) {
    std::string ierr;
    if (slots_.ReadComponentVersion(current_version_, m.component,
                                    &ctx.installed_component_version, &ierr)) {
      Log("设备已装组件 %s = %s（清单声明 %s）", m.component.c_str(),
          ctx.installed_component_version.c_str(),
          m.component_version.empty() ? "<未声明>" : m.component_version.c_str());
    } else {
      Log("已装组件版本未知（%s）→ 本次不做组件版本判重", ierr.c_str());
    }
  }
  up::ErrorCode ccode = up::ErrorCode::kNone;
  if (!up::CheckManifest(m, ctx, &ccode, &err)) {
    const bool same_release = !current_version_.empty() &&
                              up::CompareVersion(m.version, current_version_) == 0;
    // 组件版本没变同样是「重复下发」：走同一条幂等收尾。两件独立的事——
    //   · same_release   ：整包版本相同（同一次构建重发）；
    //   · same_component ：这次要装的组件版本跟设备上已有的一样（代码没变）。
    // 后者才是「每个进程一个版本号」的直接收益：单组件包每次都带新构建戳，
    // 只靠整包版本永远判不出重，等于每次白下一次包、白停一次服务。
    const bool same_component =
        m.kind == "component" && !m.component_version.empty() &&
        !ctx.installed_component_version.empty() &&
        up::CompareVersion(m.component_version, ctx.installed_component_version) == 0;
    if (ccode == up::ErrorCode::kDowngrade && (same_release || same_component)) {
      // 重复下发：幂等收尾，**不重复下载/切换**（§5.5 最后一行）
      if (same_component && !same_release) {
        Log("组件 %s 已是 %s（清单 %s，整包 %s），按重复下发处理",
            m.component.c_str(), ctx.installed_component_version.c_str(),
            m.component_version.c_str(), m.version.c_str());
      } else {
        Log("已是最新（当前 %s，清单 %s），按重复下发处理",
            current_version_.c_str(), m.version.c_str());
      }
      state_.to = current_version_;
      state_.phase = up::Phase::kIdle;
      state_.updated_at_ms = up::NowMs();
      if (persistence_ok_) {
        std::string werr;
        slots_.WriteState(state_, &werr);
      }
      PublishDone(true, up::NowMs() - action_start_ms_);
      AppendAudit("check", "up-to-date");
      return true;  // new_version 为空 = 没有新版本
    }
    return Fail(ccode, err);
  }

  Log("发现新版本 %s：%s → %s（%lld 字节，%zu 个文件）", m.version.c_str(),
      current_version_.empty() ? "<首装>" : current_version_.c_str(),
      m.version.c_str(), m.size_bytes, m.files.size());
  Log("  git=%s built=%s hw=%s abi=%s min_from=%s", m.git_commit.c_str(),
      m.built_at.c_str(), m.hw.c_str(), m.abi.c_str(), m.min_from.c_str());
  Log("  形态=%s%s%s proto_ver=%d requires=%zu", m.kind.c_str(),
      m.component.empty() ? "" : " 组件=", m.component.c_str(), m.proto_ver,
      m.requires.size());

  // ---- ABI 早检（M3）：组件包在 CHECKING 就把 requires 比一遍 ----
  // 为什么提前：下载几十 MB 之后才发现 ABI 不匹配，等于白跑一趟流量
  //（板端多是 4G/NB 回传，一次全量包不便宜）。这里比的是 **current release**
  // 里已装组件的 abi.json —— 组合式 release 里那些组件正是从 current 硬链接
  // 过来的，所以这份比对与最终组合结果等价，不是「抽样」。
  if (m.kind == "component" && !m.requires.empty() && !current_version_.empty()) {
    up::ErrorCode acode = up::ErrorCode::kNone;
    std::string aerr;
    if (!slots_.CheckAbiRequirements(current_version_, m.requires,
                                     cfg_.require_abi_stamp, &acode, &aerr))
      return Fail(acode, "ABI 预检失败（未下载、未切链）: " + aerr);
    Log("ABI 预检通过：%zu 条依赖与 current(%s) 一致", m.requires.size(),
        current_version_.c_str());
  }

  state_.from = current_version_;
  state_.to = m.version;
  state_.updated_at_ms = up::NowMs();
  if (persistence_ok_) {
    std::string werr;
    if (!slots_.WriteState(state_, &werr))
      Log("写状态失败（继续）: %s", werr.c_str());
  }

  if (new_version != nullptr) *new_version = m.version;
  if (out != nullptr) *out = m;
  return true;
}

// ------------------------------------------------------------------
// DOWNLOADING + VERIFYING
// ------------------------------------------------------------------
bool Session::DoDownload(const std::string &pkg_url) {
  std::string err;
  if (!up::MakeDirs(slots_.download_dir(), &err))
    return Fail(up::ErrorCode::kSpace, "下载目录不可用: " + err);

  // 水位检查：下载前先算，空间不够就别浪费流量（§6.2 DOWNLOADING）
  const long long need_mb =
      manifest_.size_bytes / (1024LL * 1024LL) + cfg_.slot.free_space_min_mb;
  const long long free_mb = slots_.FreeSpaceMb(slots_.download_dir());
  if (free_mb >= 0 && free_mb < need_mb) {
    char buf[256];
    std::snprintf(buf, sizeof(buf), "磁盘不足：余量 %lld MB，需要 %lld MB（含水位 %d MB）",
                  free_mb, need_mb, cfg_.slot.free_space_min_mb);
    return Fail(up::ErrorCode::kSpace, buf);
  }
  if (free_mb >= 0) Log("磁盘余量 %lld MB（本次需要 %lld MB）", free_mb, need_mb);

  EnterPhase(up::Phase::kDownloading, 0);

  // 包名规则见 §5.1：evs-app-<version>-<hw>.tar.gz
  std::string name = pkg_url;
  if (name.empty())
    name = "evs-app-" + manifest_.version + "-" + manifest_.hw + ".tar.gz";
  pkg_path_ = slots_.download_dir() + "/" + BaseName(name);

  if (dry_run_) {
    Log("[dry-run] 将下载 %s → %s（跳过）", name.c_str(), pkg_path_.c_str());
    return true;
  }

  // 进度：Fetcher 只报「已落盘字节数」，百分比用清单里的 size_bytes 换算。
  // 节流两级：Fetcher 侧 ~200ms 采样一次，这里再按「百分比真的变了」过滤 ——
  // 否则快网下一次 19MB 包会连发几十条 evt/progress，MQTT 侧纯属刷屏。
  // 上限卡 99：100 留给校验通过之后（下载完 ≠ 可用，sha256 还没算）。
  const long long total_bytes = manifest_.size_bytes;
  int last_percent = 0;  // 0% 已经由上面的 EnterPhase(kDownloading, 0) 发过了
  auto on_progress = [this, total_bytes, &last_percent](long long done) {
    if (total_bytes <= 0) return;
    int pct = static_cast<int>(done * 100 / total_bytes);
    if (pct > 99) pct = 99;
    if (pct <= last_percent) return;
    last_percent = pct;
    state_.percent = pct;
    PublishProgress();
  };

  // 校验失败后的自救：删包 + 删 .part 从头再下一次（**只允许一次**）。
  //
  // 为什么：`-C -` 是按字节续传，只看长度不看内容。上一次下到一半时远端换了包
  // （或 .part 是别的版本残留），续传会拼出「前一半旧包 + 后一半新包」——长度
  // 可能恰好对上，sha256 一定不对。不删它就会永远失败：下一轮仍然接着这个毒
  // 文件往下写，重试多少次结论都一样，只能人工进板子手删。代价是一次全量流量，
  // 但只有校验真的失败才走这条路。
  bool dropped_poisoned_part = false;
  auto drop_poisoned_part = [this, &dropped_poisoned_part](const std::string &why) {
    if (dropped_poisoned_part) return false;
    dropped_poisoned_part = true;
    Log("包体校验失败（%s）→ 丢弃 %s 后整包重下一次", why.c_str(),
        (pkg_path_ + ".part").c_str());
    ::unlink(pkg_path_.c_str());
    ::unlink((pkg_path_ + ".part").c_str());
    return true;
  };

  for (;;) {
    up::ErrorCode code = up::ErrorCode::kNone;
    if (!fetcher_.FetchToFile(name, pkg_path_, &code, &err, on_progress))
      return Fail(code, "下载失败: " + err);

    // ---------- VERIFYING：size_bytes 先挡住截断，再算 payload_sha256 ----------
    EnterPhase(up::Phase::kVerifying);
    struct stat st;
    if (::stat(pkg_path_.c_str(), &st) != 0)
      return Fail(up::ErrorCode::kApply, "取不到包大小: " + pkg_path_);

    if (static_cast<long long>(st.st_size) != manifest_.size_bytes) {
      const std::string why =
          "包大小不符：清单 " + std::to_string(manifest_.size_bytes) + " 字节，实际 " +
          std::to_string(static_cast<long long>(st.st_size));
      if (drop_poisoned_part(why)) {
        last_percent = 0;  // 第二轮：EnterPhase(kDownloading, 0) 会把 0 重发一次
        EnterPhase(up::Phase::kDownloading, 0);
        continue;
      }
      return Fail(up::ErrorCode::kHash, why);
    }

    std::string hex;
    std::string herr;
    // 算不出来（读盘错）重下也没用，直接失败
    if (!up::Sha256File(pkg_path_, &hex, &herr))
      return Fail(up::ErrorCode::kHash, "算 sha256 失败: " + herr);
    if (!up::HexEqual(hex, manifest_.payload_sha256)) {
      const std::string why =
          "payload_sha256 不符：清单 " + manifest_.payload_sha256 + "，实际 " + hex;
      if (drop_poisoned_part(why)) {
        last_percent = 0;
        EnterPhase(up::Phase::kDownloading, 0);
        continue;
      }
      return Fail(up::ErrorCode::kHash, why);
    }

    state_.percent = 100;
    Log("包体校验通过（%lld 字节, sha256=%s）", static_cast<long long>(st.st_size),
        hex.c_str());
    return true;
  }
}

// ------------------------------------------------------------------
// 一条龙：CHECKING → DOWNLOADING → VERIFYING → STAGING → ACTIVATING
//        → HEALTH_CHECKING → COMMITTED（§6.1）
//
// dry-run 会在这条链的"动线上"之前停住并把完整计划打出来（见下方 [dry-run] 段）。
// ------------------------------------------------------------------
bool Session::DoApply() {
  action_start_ms_ = up::NowMs();
  state_.message.clear();

  std::string new_version;
  up::Manifest m;
  if (!DoCheck(&new_version, &m)) return false;
  if (new_version.empty()) return true;  // 已是最新（DoCheck 内已发 done）
  manifest_ = m;

  if (!DoDownload(pkg_url_override_)) return false;

  // ---------- dry-run：把"将要做什么"完整打出来，然后原样退出 ----------
  //
  // 为什么 dry-run 必须打印完整计划而不是提前 return：这个模式的唯一价值就是
  // "上线前用真配置照一遍，看清楚停哪些服务、切到哪个版本"，提前 return 等于没做。
  if (dry_run_) {
    Log("[dry-run] 计划（以下动作均未执行：不落盘、不停服务、不切链）:");
    Log("  1) 解包 %s → %s", pkg_path_.c_str(),
        slots_.staged_dir(manifest_.version).c_str());
    Log("  2) 逐文件校验 %zu 个文件（sha256 + mode + 白名单）",
        manifest_.files.size());
    Log("  3) 晋升 → %s", slots_.release_dir(manifest_.version).c_str());
    if (manifest_.kind == "component") {
      Log("     形态=组件包(%s)：其余 %zu 个组件将从 previous(%s) 硬链接组合",
          manifest_.component.c_str(),
          cfg_.components.empty() ? 0 : cfg_.components.size() - 1,
          from_version_.empty() ? "<无>" : from_version_.c_str());
    } else {
      Log("     形态=整包：%s 整目录 rename 晋升", manifest_.version.c_str());
    }
    Log("  3b) ABI 门禁：本包 abi_stamp=%s，requires %zu 条（require_stamp=%d）",
        manifest_.abi_stamp.empty() ? "<未声明>" : manifest_.abi_stamp.c_str(),
        manifest_.requires.size(), cfg_.require_abi_stamp ? 1 : 0);
    Log("  3c) 依赖闭包(E_DEPS)：自研库前缀 %zu 个，平台库目录 %zu 个",
        cfg_.own_lib_prefixes.size(), cfg_.platform_lib_dirs.size());
    Log("  4) 停服务（逆序，共 %zu 个）:", cfg_.service_units.size());
    for (size_t i = cfg_.service_units.size(); i > 0; --i)
      Log("       %s", cfg_.service_units[i - 1].c_str());
    Log("  5) 切换 current → %s（previous 保留 %s）", manifest_.version.c_str(),
        from_version_.c_str());
    Log("  6) 起服务（正序）:");
    for (size_t i = 0; i < cfg_.service_units.size(); ++i)
      Log("       %s", cfg_.service_units[i].c_str());
    Log("  7) 健康检查（%s；帧率下限 %d fps，探测 %d 秒）",
        cfg_.health.rtsp_url.c_str(), cfg_.health.min_fps,
        cfg_.health.probe_timeout_sec);
    Log("  8) 清理旧版本（保留 %d 个，current/previous 永不删）",
        cfg_.slot.keep_versions);
    state_.phase = up::Phase::kIdle;
    state_.updated_at_ms = up::NowMs();
    if (persistence_ok_) {
      std::string werr;
      slots_.WriteState(state_, &werr);
    }
    AppendAudit("apply", "dry-run");
    return true;
  }
  // ---------- STAGING：解包 → 逐文件校验 → 晋升到 releases/（§6.2）----------
  EnterPhase(up::Phase::kStaging);
  up::ErrorCode code = up::ErrorCode::kNone;
  std::string err;
  if (!slots_.ExtractPackage(pkg_path_, manifest_.version, &code, &err))
    return Fail(code, err);
  if (!slots_.VerifyStagedFiles(manifest_.version, manifest_.files, &code, &err))
    return Fail(code, err);
  // VerifyStagedFiles 在 manifest.files 为空时会把「跳过」写在 err 里（不算失败），
  // 这里原样打进日志，避免以后被误认为"逐文件校验也过了"。
  if (!err.empty()) Log("暂存校验备注: %s", err.c_str());

  // 晋升分两条路（M3）：
  //   整包（kind=full）→ 整个暂存目录 rename 成 releases/<ver>（M2 原语义，不变）
  //   组件包（kind=component）→ 只把本组件放进 releases/<ver>/<comp>，
  //                             其余组件从 previous 硬链接过来拼成完整 release
  // 为什么组件包必须「组合」而不是「只放自己」：releases/<ver> 是服务启动时
  // 唯一的根（二进制路径与 LD_LIBRARY_PATH 都指向它）。只放一个组件的话，
  // 切到新版本后 media 的目录根本不存在 —— 那不是升级，是删除。
  if (manifest_.kind == "component") {
    if (!slots_.PromoteComponentStaged(manifest_.version, manifest_.component,
                                       cfg_.components, from_version_, &code, &err))
      return Fail(code, "组件晋升失败: " + err);
    Log("组件 '%s' 已晋升到 %s（其余组件从 %s 硬链接组合）",
        manifest_.component.c_str(),
        slots_.release_dir(manifest_.version).c_str(),
        from_version_.empty() ? "<无>" : from_version_.c_str());
  } else {
    if (!slots_.PromoteStaged(manifest_.version, &code, &err))
      return Fail(code, "晋升失败: " + err);
    // 整包也留一份 version.json：排障时能直接问出「这版是整包还是组合出来的」
    std::vector<up::ReleaseComponentSource> sources;
    std::vector<std::string> comps;
    std::string lerr;
    if (up::ListSubdirs(slots_.release_dir(manifest_.version), &comps, &lerr)) {
      for (size_t i = 0; i < comps.size(); ++i) {
        up::ReleaseComponentSource s;
        s.component = comps[i];
        s.from = manifest_.version;
        s.mode = "package";
        sources.push_back(s);
      }
      std::string werr;
      if (!slots_.WriteReleaseInfo(manifest_.version, "full", std::string(), sources,
                                   &werr))
        Log("写 version.json 失败（非致命）: %s", werr.c_str());
    }
  }
  Log("暂存区已晋升到 %s", slots_.release_dir(manifest_.version).c_str());

  // ---------- 切链前两道门禁（M3）：ABI 契约 + 依赖闭包 ----------
  //
  // 顺序固定：先 ABI（比两个哈希，快），再闭包（要扫每个 ELF）。
  // 两道都在 ACTIVATING **之前**：一旦切了链才发现不合格，代价是一次真停服 +
  // 回滚，而且根因会被 health 报成 E_HEALTH（看不出是缺库还是协议不匹配）。
  if (!slots_.CheckOwnAbiStamp(manifest_.version, manifest_.component,
                               manifest_.abi_stamp, cfg_.require_abi_stamp, &code,
                               &err))
    return Fail(code, err);
  if (!slots_.CheckAbiRequirements(manifest_.version, manifest_.requires,
                                   cfg_.require_abi_stamp, &code, &err))
    return Fail(code, err);
  if (!slots_.CheckClosure(manifest_.version, cfg_.own_lib_prefixes,
                           cfg_.platform_lib_dirs, &code, &err))
    return Fail(code, err);
  Log("门禁通过：ABI 戳一致、依赖闭包完整（requires %zu 条已比对）",
      manifest_.requires.size());


  // ---------- ACTIVATING：到这一步才动线上业务（§6.2）----------
  //
  // 顺序（不可交换）：
  //   ① 停全部服务（逆序：comm 先于 media）—— 停不干净就**不切链**
  //   ② 原子换 current（一次 rename）
  //   ③ 按正序起服务 —— 起不来就回滚（DoRollback 自带"控制不了服务就不切链"的防护）
  // 为什么第①步失败必须直接放弃：切了链但没停进程，会变成"链指向新版本、
  // 进程还是旧版本的残留"，比升级失败更难收拾。
  EnterPhase(up::Phase::kActivating);
  if (!StopServices(&err))
    return Fail(up::ErrorCode::kApply, "停服务失败（未切链）: " + err);
  Log("已停服务: %zu 个（逆序）", cfg_.service_units.size());

  if (!slots_.SwitchCurrent(manifest_.version, true, &err)) {
    // 链没换成 → 把服务起回来，保持原状
    std::string serr;
    if (!StartServices(&serr))
      Log("切链失败后起回服务也失败（需人工介入）: %s", serr.c_str());
    return Fail(up::ErrorCode::kApply, "切换 current 失败: " + err);
  }
  Log("current → %s（previous 保留 %s）", manifest_.version.c_str(),
      from_version_.c_str());

  if (!StartServices(&err))
    return DoRollback("start-failed", up::ErrorCode::kApply);

  // ---------- HEALTH_CHECKING ----------
  EnterPhase(up::Phase::kHealthChecking);
  const up::HealthChecker health(cfg_.health);
  const up::HealthResult hr = health.CheckAll();
  Log("健康检查: %s（port_alive=%d fps=%d）", hr.detail.c_str(),
      hr.port_alive ? 1 : 0, hr.fps);
  if (!hr.ok) return DoRollback("unhealthy", up::ErrorCode::kHealth);

  // ---------- COMMITTED ----------
  state_.phase = up::Phase::kCommitted;
  state_.boot_count = 0;
  state_.percent = 100;
  state_.updated_at_ms = up::NowMs();
  if (persistence_ok_) {
    std::string werr;
    slots_.WriteState(state_, &werr);
  }
  std::string perr;
  if (!slots_.PruneOldReleases(&perr))
    Log("旧版本清理未做（非致命，下次启动重试）: %s", perr.c_str());

  current_version_ = manifest_.version;
  PublishDone(false, up::NowMs() - action_start_ms_);
  AppendAudit("apply", "done");

  // COMMITTED 是「已确认」的终态，落盘后回 IDLE，等下次命令
  state_.phase = up::Phase::kIdle;
  if (persistence_ok_) {
    std::string werr;
    slots_.WriteState(state_, &werr);
  }

  // 最后才重启自己：整包升级已经把 evs_upgrade 的二进制换掉了，
  // 但这个进程还在用旧 inode 里的代码跑。放最后是因为前面任何一步失败
  // （尤其回滚）都需要"当前这个已知能跑的进程"来完成。
  if (cfg_.restart_self && !dry_run_) RestartSelfDeferred();
  return true;
}

// ------------------------------------------------------------------
// ROLLING_BACK（§7.3）
//
// 顺序：停服务 → 切回 previous → 起服务 → 上报。
// ⚠ 关键防护：**控制不了服务就绝不切链**。切了链但服务没起来，比不回滚更糟
//   （会变成「链指向老版本、进程还是新版本的残留」这种半死状态）。
// ------------------------------------------------------------------
bool Session::DoRollback(const std::string &reason, up::ErrorCode cause) {
  EnterPhase(up::Phase::kRollingBack);

  std::string prev;
  std::string err;
  if (!slots_.ReadPreviousVersion(&prev, &err))
    return Fail(up::ErrorCode::kRollback, "读 previous 失败: " + err);
  if (prev.empty())
    return Fail(up::ErrorCode::kRollback,
                "没有 previous（首次安装或已清理），无法回滚；原因=" + reason);

  // ① 先证明「控制得了服务」——查不到状态就绝不切链（§7.3 的关键防护）
  {
    bool active = false;
    if (!svc_.IsActive(cfg_.service_units[0], &active, &err))
      return Fail(up::ErrorCode::kRollback,
                  "无法查询 " + cfg_.service_units[0] +
                      " 的状态，本次未做任何切换: " + err);
  }

  if (dry_run_) {
    Log("[dry-run] 将回滚 %s → %s（跳过）", current_version_.c_str(), prev.c_str());
    return true;
  }

  if (!StopServices(&err))
    return Fail(up::ErrorCode::kRollback, "停服务失败（未切链）: " + err);
  if (!slots_.SwitchCurrent(prev, false, &err)) {
    std::string serr;
    if (!StartServices(&serr))
      Log("切回 previous 失败后起回服务也失败（需人工介入）: %s", serr.c_str());
    return Fail(up::ErrorCode::kRollback, "切回 previous 失败: " + err);
  }
  if (!StartServices(&err)) {
    // 回滚也起不来 → 恢复模式（§7.5）：只能留待人工介入
    state_.phase = up::Phase::kRecovery;
    state_.code = up::ToString(up::ErrorCode::kRecovery);
    state_.message = "回滚到 " + prev + " 后仍无法启动: " + err +
                     "；请人工介入（阶段/路径见 upgrade.json 与 upgrade.log）";
    state_.updated_at_ms = up::NowMs();
    if (persistence_ok_) {
      std::string werr;
      slots_.WriteState(state_, &werr);
    }
    Log("%s", state_.message.c_str());
    PublishFailed(up::Phase::kRollingBack, state_.code, false, state_.message);
    AppendAudit("rollback", "failed");
    return false;
  }

  current_version_ = prev;
  state_.phase = up::Phase::kIdle;
  state_.code = up::ToString(cause);
  state_.message = "已回滚到 " + prev + "（原因：" + reason + "）";
  state_.updated_at_ms = up::NowMs();
  if (persistence_ok_) {
    std::string werr;
    slots_.WriteState(state_, &werr);
  }
  Log("回滚完成：current → %s（原因 %s）", prev.c_str(), reason.c_str());
  PublishFailed(up::Phase::kRollingBack, state_.code, true, state_.message);
  AppendAudit("rollback", "done");
  return true;
}

// ------------------------------------------------------------------
// --on-media-started（§7.2）：只做 boot_count += 1
//
// 为什么由 media 的 ExecStartPost 调：媒体进程起不来时，常驻的 evs_upgrade
// 可能已被 systemd 一起停掉；ExecStartPost 是「真的启动成功」唯一不会漏的计数点。
//
// 约定：**永远返回 true**。这个钩子如果非 0 退出，会让 systemd 认为启动失败，
// 进而触发 OnFailure 回滚 —— 那是灾难。计数失败只打日志。
// ------------------------------------------------------------------
bool Session::OnMediaStarted() {
  if (!persistence_ok_) {
    Log("状态不可持久化，跳过 boot_count");
    return true;
  }
  up::UpgradeState st;
  std::string err;
  if (!slots_.ReadState(&st, &err)) {
    Log("读状态失败，跳过 boot_count: %s", err.c_str());
    return true;
  }
  if (st.phase != up::Phase::kHealthChecking) {
    Log("不在健康检查窗口（phase=%s），忽略 boot_count", up::ToString(st.phase));
    return true;
  }

  st.boot_count += 1;
  st.updated_at_ms = up::NowMs();
  if (!slots_.WriteState(st, &err)) Log("写 boot_count 失败: %s", err.c_str());
  Log("boot_count=%d（上限 %d）：%s → %s", st.boot_count, cfg_.boot_count_max,
      st.from.c_str(), st.to.c_str());

  if (st.boot_count > cfg_.boot_count_max) {
    Log("连续启动超过上限 → 强制回滚（E_HEALTH）");
    st.code = up::ToString(up::ErrorCode::kHealth);
    st.message = "新版本连续启动 " + std::to_string(st.boot_count) + " 次未确认";
    slots_.WriteState(st, &err);
    state_ = st;
    PublishFailed(up::Phase::kHealthChecking, st.code, false, st.message);
    DoRollback("boot_count", up::ErrorCode::kHealth);  // 返回值不影响退出码
  }
  return true;
}

// ------------------------------------------------------------------
// --verify=<manifest>：只验本地清单签名（发布机自检 / 排障）
// 不联网、不看 current，因此开发机上也能跑。
// ------------------------------------------------------------------
bool Session::VerifyLocal(const std::string &manifest_path,
                          const std::string &sig_path) {
  const std::string sig =
      sig_path.empty() ? (manifest_path + ".sig") : sig_path;
  Log("验签：清单 %s，签名 %s，公钥 %s", manifest_path.c_str(), sig.c_str(),
      cfg_.public_key.c_str());

  std::string err;
  if (!up::VerifyManifestSignature(cfg_.public_key, manifest_path, sig, &err)) {
    Log("验签失败: %s", err.c_str());
    return false;
  }

  std::string text;
  if (!up::ReadFileBytes(manifest_path, &text, &err)) {
    Log("读清单失败: %s", err.c_str());
    return false;
  }
  up::Manifest m;
  up::ErrorCode code = up::ErrorCode::kNone;
  if (!up::ParseManifest(text, &m, &code, &err)) {
    Log("清单不合法: %s", err.c_str());
    return false;
  }
  Log("签名 OK：version=%s git=%s built=%s", m.version.c_str(),
      m.git_commit.c_str(), m.built_at.c_str());
  Log("  target: hw=%s abi=%s min_from=%s", m.hw.c_str(), m.abi.c_str(),
      m.min_from.c_str());
  Log("  payload_sha256=%s size=%lld files=%zu", m.payload_sha256.c_str(),
      m.size_bytes, m.files.size());
  Log("  rollback: keep_versions=%d boot_count_max=%d", m.keep_versions,
      m.boot_count_max);

  // 兼容性只做提示（发布机自检时本机通常没有 current）
  up::ManifestContext ctx;
  ctx.current_version = current_version_;
  ctx.hw = cfg_.hw;
  ctx.abi = cfg_.abi;
  ctx.allow_downgrade = cfg_.allow_downgrade;
  up::ErrorCode ccode = up::ErrorCode::kNone;
  if (!up::CheckManifest(m, ctx, &ccode, &err))
    Log("兼容性提示（%s）: %s", up::ToString(ccode), err.c_str());
  return true;
}

// ------------------------------------------------------------------
// --status：把「盘上真实状态」打全（排障第一步永远先看这个）
// ------------------------------------------------------------------
void Session::PrintStatus() const {
  std::string cur;
  std::string prev;
  std::string err;
  slots_.ReadCurrentVersion(&cur, &err);
  slots_.ReadPreviousVersion(&prev, &err);

  Log("install_root = %s", cfg_.slot.install_root.c_str());
  Log("  current    -> %s", cur.empty() ? "<无>" : cur.c_str());
  Log("  previous   -> %s", prev.empty() ? "<无>" : prev.c_str());
  Log("  releases   = %s", slots_.releases_dir().c_str());
  Log("  staging    = %s", slots_.staging_dir().c_str());
  Log("data_root    = %s", cfg_.slot.data_root.c_str());
  const long long free_mb = slots_.FreeSpaceMb(slots_.download_dir());
  if (free_mb >= 0) {
    Log("  download   = %s（余量 %lld MB）", slots_.download_dir().c_str(), free_mb);
  } else {
    // 目录还不存在 / 不可写：statvfs 会失败，别显示成「-1 MB」误导排障
    Log("  download   = %s（余量未知：目录不存在或不可读）",
        slots_.download_dir().c_str());
  }
  Log("  state_file = %s", slots_.state_file().c_str());
  Log("  持久化     = %s", persistence_ok_ ? "开" : "关（目录不可写）");
  Log("state: phase=%s from=%s to=%s boot_count=%d percent=%d code=%s",
      up::ToString(state_.phase),
      state_.from.empty() ? "-" : state_.from.c_str(),
      state_.to.empty() ? "-" : state_.to.c_str(), state_.boot_count,
      state_.percent, state_.code.empty() ? "-" : state_.code.c_str());
  if (!state_.message.empty()) Log("       message=%s", state_.message.c_str());
  Log("       updated=%s", up::FormatTimeMs(state_.updated_at_ms).c_str());
  Log("source: %s:%s（manifest=%s sig=%s）", cfg_.source.type.c_str(),
      cfg_.source.base_url.c_str(), cfg_.manifest_name.c_str(),
      cfg_.signature_name.c_str());
  Log("verify: public_key=%s allow_downgrade=%d", cfg_.public_key.c_str(),
      cfg_.allow_downgrade ? 1 : 0);
  Log("target: hw=%s abi=%s", cfg_.hw.c_str(),
      cfg_.abi.empty() ? "<不校验>" : cfg_.abi.c_str());
  // ---- M3 坐标：组件全集 / 自研库判据 / 平台库目录 / ABI 门禁强度 ----
  {
    std::string comps;
    for (size_t i = 0; i < cfg_.components.size(); ++i)
      comps += (i == 0 ? "" : ",") + cfg_.components[i];
    Log("components: %s", comps.c_str());
    // 每个进程自己的版本号（2026-12-04）：排障第一句话就是「media 是 1.02.01、
    // comm 还是 1.01.03」。读不到（老包的 abi.json 没记）标 unknown，不是错误。
    if (!cur.empty()) {
      std::string vs;
      for (size_t i = 0; i < cfg_.components.size(); ++i) {
        std::string v;
        std::string verr;
        if (!slots_.ReadComponentVersion(cur, cfg_.components[i], &v, &verr))
          v = "unknown";
        vs += (i == 0 ? "" : " ") + cfg_.components[i] + "=" + v;
      }
      Log("component_versions: %s（release %s）", vs.c_str(), cur.c_str());
    }
    Log("deps: 自研库前缀 %zu 个，平台库目录 %zu 个%s", cfg_.own_lib_prefixes.size(),
        cfg_.platform_lib_dirs.size(),
        cfg_.platform_lib_dirs.empty() ? "（未配：第三方 .so 只认 release 内 lib/）" : "");
    Log("abi: require_stamp=%d%s", cfg_.require_abi_stamp ? 1 : 0,
        cfg_.require_abi_stamp ? "（缺 abi.json 即拒）"
                               : "（缺 abi.json 只跳过比对）");
  }
  Log("health: rtsp=%s min_fps=%d stable_sec=%d ffprobe=%s",
      cfg_.health.rtsp_url.c_str(), cfg_.health.min_fps,
      cfg_.health.stable_sec,
      cfg_.health.ffprobe_path.empty() ? "<PATH 查找>" : cfg_.health.ffprobe_path.c_str());
  Log("comm: protocol=%s channel=%s sub=%s pub_prefix=%s", cfg_.protocol.c_str(),
      cfg_.channel_name.c_str(), cfg_.sub_topic.c_str(), cfg_.pub_prefix.c_str());
  Log("OpenSSL: 编译期 %s / 运行期 %s", up::OpenSslCompileTimeVersion(),
      up::OpenSslRuntimeVersion());
}

// ------------------------------------------------------------------
// 命令分发
//
// 收包线程只入队；真正的状态机动作全部在主线程执行（见类注释的线程模型）。
// ------------------------------------------------------------------
void Session::OnFrame(const std::string &channel,
                      const evs::comm::CommFrame &frame) {
  if (channel != cfg_.channel_name) return;  // done/failed 是只发通道

  // frame.data 只在回调期间有效（comm_types.h）→ 立刻拷成 std::string
  std::string text;
  if (frame.data != nullptr && frame.size > 0)
    text.assign(reinterpret_cast<const char *>(frame.data), frame.size);

  nlohmann::json j;
  try {
    j = nlohmann::json::parse(text);
  } catch (const std::exception &e) {
    Log("丢弃坏包（peer=%s topic=%s）: %s", frame.peer.c_str(),
        frame.topic.c_str(), e.what());
    return;
  }
  if (!j.is_object()) {
    Log("丢弃：payload 不是对象（topic=%s）", frame.topic.c_str());
    return;
  }

  Command cmd;
  if (j.contains("action") && j["action"].is_string())
    cmd.action = j["action"].get<std::string>();
  else if (!frame.topic.empty()) {
    // 兜底：按主题最后一段路由（evs/v1/upgrade/cmd/check → check）
    const size_t pos = frame.topic.find_last_of('/');
    cmd.action =
        (pos == std::string::npos) ? frame.topic : frame.topic.substr(pos + 1);
  }
  if (j.contains("url") && j["url"].is_string())
    cmd.url = j["url"].get<std::string>();
  if (j.contains("reason") && j["reason"].is_string())
    cmd.reason = j["reason"].get<std::string>();
  if (j.contains("force") && j["force"].is_boolean())
    cmd.force = j["force"].get<bool>();

  if (cmd.action != "check" && cmd.action != "download" &&
      cmd.action != "apply" && cmd.action != "rollback") {
    Log("丢弃未知命令 '%s'（topic=%s）", cmd.action.c_str(), frame.topic.c_str());
    return;
  }

  std::lock_guard<std::mutex> lock(cmd_mutex_);
  if (cmds_.size() >= 8) {
    Log("命令队列已满（8），丢弃 '%s'", cmd.action.c_str());
    return;
  }
  cmds_.push_back(cmd);
  Log("收到命令 %s（队列 %zu）", cmd.action.c_str(), cmds_.size());
}

void Session::DrainCommands() {
  for (;;) {
    Command cmd;
    {
      std::lock_guard<std::mutex> lock(cmd_mutex_);
      if (cmds_.empty()) return;
      cmd = cmds_.front();
      cmds_.pop_front();
    }
    HandleCommand(cmd);
  }
}

void Session::HandleCommand(const Command &cmd) {
  if (Busy() && !cmd.force) {
    Log("已有升级在进行（%s），拒绝 %s", up::ToString(state_.phase),
        cmd.action.c_str());
    PublishFailed(state_.phase, up::ToString(up::ErrorCode::kBusy), false,
                  "已有升级在进行");
    return;
  }

  action_start_ms_ = up::NowMs();
  Log("执行命令: %s", cmd.action.c_str());
  bool ok = true;

  if (cmd.action == "check") {
    std::string v;
    up::Manifest m;
    ok = DoCheck(&v, &m);
    if (ok && !v.empty()) {
      Log("check: 有新版本 %s（等 apply 命令）", v.c_str());
      // 云端必须收到一条**终态**事件才知道结果。只发 progress(checking) 的话，
      // 平台侧永远停在"检查中"（2026-12-04 实测 evt/# 只收到一条 progress，
      // 见 BUG_CASES §2.32）。已是最新的分支在 DoCheck 内部已经发过 done
      // （up_to_date），这里不能再发，否则云端收到两条终态。
      PublishDone(false, up::NowMs() - action_start_ms_);
      AppendAudit("check", "found");
    }
  } else if (cmd.action == "download") {
    std::string v;
    up::Manifest m;
    ok = DoCheck(&v, &m);
    if (ok && !v.empty()) {
      manifest_ = m;
      ok = DoDownload(cmd.url);
      if (ok) {
        // 与 check 同一条契约：**每个动作都要有终态**，否则远程只能等到超时
        // （2026-12-04 实测：download 打完「命令 download 完成」就没了，
        //  mqtt_upgrade.sh 卡到 900s 后 rc=3，见 BUG_CASES §2.34）。
        // 失败分支由 DoCheck/DoDownload 内部的 Fail() 发 failed，这里只管成功；
        // v 为空（已是最新）时 DoCheck 内部已发过 done(up_to_date)，不能发第二条。
        PublishDone(false, up::NowMs() - action_start_ms_);
        AppendAudit("download", "done");
      }
    }
  } else if (cmd.action == "apply") {
    pkg_url_override_ = cmd.url;
    ok = DoApply();
  } else if (cmd.action == "rollback") {
    ok = DoRollback(cmd.reason.empty() ? "cmd" : cmd.reason,
                    up::ErrorCode::kNone);
  }
  if (ok) Log("命令 %s 完成", cmd.action.c_str());

  // check / download 都是「不产生终态」的动作：不切链、不停服、不进 COMMITTED。
  // 但 DoCheck / DoDownload 会把 phase 留在 CHECKING / VERIFYING，而 Busy() 把这两个
  // 阶段当成"升级正在跑"→ 远程流程「① check ② apply」的第二条命令直接被 E_BUSY 拒
  // （2026-12-04 实测，见 BUG_CASES §2.32）。更糟的是这个 phase 会落盘：进程重启后
  // 读回来仍然 busy，设备从此只认 force:true。动作做完了就回 IDLE，才和设备真实状态一致。
  // 说明：apply 内部也调 DoCheck/DoDownload，但它们紧接着 EnterPhase 覆盖 phase，
  // 不经过这里（这里按 cmd.action 判断，apply 不在名单里）。
  if (ok && (cmd.action == "check" || cmd.action == "download")) {
    state_.phase = up::Phase::kIdle;
    state_.updated_at_ms = up::NowMs();
    if (persistence_ok_) {
      std::string werr;
      if (!slots_.WriteState(state_, &werr))
        Log("写空闲态失败（继续）: %s", werr.c_str());
    }
  }
}

int Session::RunOnce(CliAction action, const Options &opt) {
  dry_run_ = opt.dry_run;

  switch (action) {
    case CliAction::kCheck: {
      action_start_ms_ = up::NowMs();
      std::string v;
      up::Manifest m;
      if (!DoCheck(&v, &m)) return 2;
      if (v.empty()) Log("check: 已是最新（%s）", current_version_.c_str());
      else Log("check: 发现新版本 %s", v.c_str());
      return 0;
    }
    case CliAction::kApply:
      return DoApply() ? 0 : 2;
    case CliAction::kRollback:
      return DoRollback(opt.reason.empty() ? "manual" : opt.reason,
                        up::ErrorCode::kNone)
                 ? 0
                 : 2;
    case CliAction::kOnMediaStarted:
      return OnMediaStarted() ? 0 : 2;  // 会永远返回 0（见函数注释）
    case CliAction::kVerifyLocal:
      if (opt.manifest_path.empty()) {
        Log("--verify 需要清单路径，例如 --verify=/tmp/manifest.json");
        return 1;
      }
      return VerifyLocal(opt.manifest_path, opt.signature_path) ? 0 : 2;
    case CliAction::kStatus:
      PrintStatus();
      return 0;
    case CliAction::kGenAbiStamp:
      // Run() 里已在读配置之前处理过；配置都读完了才走到这里说明调用顺序被打乱，
      // 直接转发（幂等，纯计算）。
      return RunGenAbiStamp(opt);
    case CliAction::kDaemon:
      return RunDaemon(opt);
  }
  return 1;
}

int Session::RunDaemon(const Options &opt) {
  (void)opt;
  std::signal(SIGINT, OnSignal);
  std::signal(SIGTERM, OnSignal);

  evs::comm::CommManager &mgr = evs::comm::CommManager::getInstance();
  // 回调必须在 Create 之前注册：SetReceiveCallback 只对之后创建的对象生效
  mgr.SetReceiveCallback(
      [this](const std::string &name, const evs::comm::CommFrame &frame) {
        OnFrame(name, frame);
      });
  mgr.SetStateCallback([](const std::string &name, evs::comm::CommState st) {
    Log("通道 %s 状态 %s", name.c_str(), evs::comm::ToString(st));
  });

  if (!bus_.Init(cfg_)) Log("事件上报降级为只打印（不影响状态机）");
  bus_.Start();

  PrintStatus();
  Log("常驻模式：等待 %s 下的命令（Ctrl+C 退出）", cfg_.sub_topic.c_str());

  while (g_run) {
    DrainCommands();
    struct timespec ts;
    ts.tv_sec = 0;
    ts.tv_nsec = 200L * 1000L * 1000L;  // 200ms，与 main_comm.cpp 一致
    nanosleep(&ts, nullptr);
  }

  Log("收到退出信号，停止通道");
  bus_.Stop();
  mgr.Clear();
  Log("有序退出完成");
  return 0;
}

// ------------------------------------------------------------------
// --gen-abi-stamp：给组件目录算 ABI 戳并写 <dir>/abi.json（§12.3）
//
// 为什么这条动作**不读配置文件**：它跑在发布机 / install.sh layout 里，
// 那里往往没有 upgrade.json（甚至没有 /opt/edgevision）。这一步是纯计算：
// 读组件目录里的 .so + 公开头 → 出哈希 → 写 abi.json。把它绑到配置流程上，
// 只会让 layout 在开发机上莫名其妙地失败。
// ------------------------------------------------------------------
int RunGenAbiStamp(const Options &opt) {
  if (opt.gen_dir.empty()) {
    Log("--gen-abi-stamp 需要组件目录，"
        "例如 --gen-abi-stamp=/opt/edgevision/current/media");
    return 1;
  }
  const std::string comp =
      opt.component.empty() ? BaseName(opt.gen_dir) : opt.component;
  up::AbiStamp stamp;
  std::string err;
  if (!up::ComputeAbiStamp(comp, opt.component_version, opt.gen_dir,
                           opt.headers_dir, opt.proto_ver, &stamp, &err)) {
    Log("算 ABI 戳失败: %s", err.c_str());
    return 2;
  }
  if (!up::WriteAbiStampFile(opt.gen_dir, stamp, &err)) {
    Log("写 abi.json 失败: %s", err.c_str());
    return 2;
  }
  Log("ABI 戳已生成: component=%s proto_ver=%d libs=%d non_elf=%d", comp.c_str(),
      stamp.proto_ver, stamp.libs, stamp.non_elf);
  Log("  exports_sha256=%s", stamp.exports_sha256.c_str());
  Log("  headers_sha256=%s%s", stamp.headers_sha256.c_str(),
      opt.headers_dir.empty() ? "（未给 --headers，头文件不参与）" : "");
  Log("  stamp=%s", stamp.stamp.c_str());
  Log("  → %s", up::AbiStampFilePath(opt.gen_dir).c_str());
  if (stamp.non_elf > 0)
    Log("  警告：有 %d 个 lib/*.so 不是 ELF64（解析不了），戳里已记入 non_elf",
        stamp.non_elf);
  // 最后一行单独打戳，方便脚本 `stamp=$($BIN ... | tail -1)` 取用
  std::printf("%s\n", stamp.stamp.c_str());
  std::fflush(stdout);
  return 0;
}

}  // namespace

const char *Usage() {
  return
      "用法: evs_upgrade [配置文件] [动作]\n"
      "\n"
      "动作（不带 = 常驻守护，订阅 cmd/# 等命令）:\n"
      "  --check              拉清单 + 验签 + 版本/硬件/ABI 判定（不下包）\n"
      "  --apply              检查 → 下载 → 校验 → 解包 → 切换 → 健康检查\n"
      "  --rollback           手工回滚到 previous（需 systemctl，见设计 §7.3）\n"
      "  --on-media-started   evs-media 的 ExecStartPost：boot_count += 1（§7.2）\n"
      "  --verify=<manifest>  只验本地清单签名（发布机自检；签名默认 <manifest>.sig）\n"
      "  --sig=<file>         配合 --verify 指定签名文件\n"
      "  --status             打印槽位 / 状态文件 / 剩余空间\n"
      "  --gen-abi-stamp=<dir> 给组件目录算 ABI 戳并写 <dir>/abi.json（发布侧/layout 用）\n"
      "                        配套：--headers=<dir>（公开头）、--proto-ver=N、\n"
      "                              --component=<name>（默认取目录名）、\n"
      "                              --component-version=X.Y.Z（组件自己的版本号，\n"
      "                              写进 abi.json 的 version；不进 ABI 戳）\n"
      "                        这一项不读配置文件，可独立跑\n"
      "\n"
      "其它:\n"
      "  --dry-run            只打印将要做什么，不落盘、不下载、不切链\n"
      "  --reason=<text>      --rollback 的原因，原样带进上报（如 start-limit）\n"
      "  -h, --help           显示本帮助\n"
      "\n"
      "配置文件：不给则依次找 config/upgrade.json、../config/upgrade.json\n"
      "退出码：0 成功 / 1 参数或配置错 / 2 动作失败（原因码见上报 code 字段）\n";
}

bool ParseArgs(int argc, char **argv, Options *out, std::string *err) {
  if (out == nullptr) return false;
  for (int i = 1; i < argc; ++i) {
    const std::string a(argv[i]);
    if (a == "--check") {
      out->action = CliAction::kCheck;
    } else if (a == "--apply") {
      out->action = CliAction::kApply;
    } else if (a == "--rollback") {
      out->action = CliAction::kRollback;
    } else if (a == "--on-media-started") {
      out->action = CliAction::kOnMediaStarted;
    } else if (a == "--status") {
      out->action = CliAction::kStatus;
    } else if (a == "--dry-run") {
      out->dry_run = true;
    } else if (a == "-h" || a == "--help") {
      out->help = true;
    } else if (a.compare(0, 9, "--verify=") == 0) {
      out->manifest_path = a.substr(9);
      out->action = CliAction::kVerifyLocal;
    } else if (a.compare(0, 6, "--sig=") == 0) {
      out->signature_path = a.substr(6);
    } else if (a.compare(0, 9, "--reason=") == 0) {
      out->reason = a.substr(9);
    } else if (a.compare(0, 16, "--gen-abi-stamp=") == 0) {
      out->gen_dir = a.substr(16);
      out->action = CliAction::kGenAbiStamp;
    } else if (a.compare(0, 10, "--headers=") == 0) {
      out->headers_dir = a.substr(10);
    } else if (a.compare(0, 12, "--proto-ver=") == 0) {
      out->proto_ver = std::atoi(a.substr(12).c_str());
    } else if (a.compare(0, 20, "--component-version=") == 0) {
      out->component_version = a.substr(20);
    } else if (a.compare(0, 12, "--component=") == 0) {
      out->component = a.substr(12);
    } else if (!a.empty() && a[0] == '-') {
      *err = "不认识的选项: " + a;
      return false;
    } else if (out->config_path.empty()) {
      out->config_path = a;
    } else {
      *err = "多余的位置参数: " + a + "（只接受一个配置文件路径）";
      return false;
    }
  }
  return true;
}

int Run(const Options &options) {
  if (options.help) {
    std::printf("%s", Usage());
    return 0;
  }
  // 纯计算动作，先于配置加载（见函数注释）
  if (options.action == CliAction::kGenAbiStamp) return RunGenAbiStamp(options);

  UpgradeConfig cfg;
  std::string err;
  const std::vector<std::string> candidates = CandidatePaths(options.config_path);
  std::string used_path;
  bool loaded = false;
  for (size_t i = 0; i < candidates.size(); ++i) {
    if (LoadConfig(candidates[i], &cfg, &err)) {
      used_path = candidates[i];
      loaded = true;
      break;
    }
  }
  if (!loaded) {
    std::fprintf(stderr, "[upgrade] 配置读取失败: %s\n", err.c_str());
    std::fprintf(stderr, "[upgrade] 已尝试:");
    for (size_t i = 0; i < candidates.size(); ++i)
      std::fprintf(stderr, " %s", candidates[i].c_str());
    std::fprintf(stderr, "\n[upgrade] 说明：升级进程不使用内置默认值（§10.2），配置错了比不启动更危险\n");
    return 1;
  }
  Log("配置来源: %s", used_path.c_str());
  evs::common::SetCrashTag("config", used_path.c_str());

  Session session(cfg);
  session.Init();  // 布局不可写只降级，不阻断（见函数注释）

  const int rc = session.RunOnce(options.action, options);
  if (options.action != CliAction::kDaemon)
    Log("动作结束：exit=%d", rc);
  return rc;
}

}  // namespace upgrade_service
}  // namespace evs
