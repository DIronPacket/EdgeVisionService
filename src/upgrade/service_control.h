#ifndef EVS_UPGRADE_SERVICE_CONTROL_H
#define EVS_UPGRADE_SERVICE_CONTROL_H

#include <string>
#include <vector>

namespace evs {
namespace upgrade {

// systemd 控制配置（config/upgrade.json 的 services 段，§10.2）
struct ServiceControlConfig {
  std::string systemctl_bin = "systemctl";  // 空 = 走 PATH
  // 允许操作的白名单。**空 = 只按命名规则校验**（evs-*.service），
  // 非空时要求「在名单里」且「命名规则通过」——双重校验，防止配置文件被改后
  // 就能停 sshd 这种提权路径。
  std::vector<std::string> allowed_units;
  int stop_timeout_sec = 5;
  int start_timeout_sec = 3;
};

// 单元名安全规则：^evs-[a-z0-9-]+\.service$
// 只做字符串判断，不碰磁盘；真值由 systemd 决定。
bool IsSafeUnitName(const std::string &unit);

// systemd 服务控制器。
//
// 职责边界：只负责「停 / 起 / 查状态」，**不判断业务健康**（那是 health_check），
// **不决定切换时机**（那是状态机）。
//
// 为什么必须白名单：evs_upgrade 以较高权限运行且会调 systemctl，
// 一旦配置可被篡改，没有白名单就等于给了一个任意 unit 控制器（§8.1）。
class ServiceController {
 public:
  ServiceController();
  explicit ServiceController(const ServiceControlConfig &cfg);

  void set_config(const ServiceControlConfig &cfg) { cfg_ = cfg; }
  const ServiceControlConfig &config() const { return cfg_; }

  bool Stop(const std::string &unit, int timeout_sec, std::string *err);
  bool Start(const std::string &unit, int timeout_sec, std::string *err);

  // ActiveState == "active" 才算在跑（"activating" 不算：切换后要能立刻判死）
  bool IsActive(const std::string &unit, bool *active, std::string *err);
  // NRestarts（§7.1 判据 2）。取不到返回 false。
  bool Restarts(const std::string &unit, int *n, std::string *err);

  // ---- 事务化批量操作：这些才是状态机真正要用的一对 ----
  //
  // StopAll：按 units 的**逆序**停（先停下游），任一失败就把「已停的」按正序起回来，
  //          然后返回 false。绝不留下「停了一半」的设备。
  // StartAll：按 units 的**正序**起，任一失败就把「已起的」按逆序停回去，返回 false。
  bool StopAll(const std::vector<std::string> &units, int timeout_sec,
               std::string *err);
  bool StartAll(const std::vector<std::string> &units, int timeout_sec,
                std::string *err);

 private:
  bool Allowed(const std::string &unit, std::string *err) const;
  std::string Binary() const;
  ServiceControlConfig cfg_;
};

}  // namespace upgrade
}  // namespace evs

#endif  // EVS_UPGRADE_SERVICE_CONTROL_H
