# scripts/deploy/ —— 部署产物（全栈 systemd 单元 + 一键安装）

> 目标：**一条命令让 broker（MQTT 服务端）+ `evs_media` + `evs_comm` + `evs_upgrade` 开机自启**。
> 完整命令与实测输出在 [../../docs/ops/COMMANDS.md §12](../../docs/ops/COMMANDS.md)；
> 升级相关的 unit 设计依据在 [../../docs/design/DESIGN_UPGRADE.md §7.4 / §11.4](../../docs/design/DESIGN_UPGRADE.md)。

```text
scripts/deploy/
├── README.md                ← 本页
├── install.sh               ← ★ 渲染 + 安装 + 启停 + 自检 + 卸载
├── evs.target               ← 聚合入口（开机只 enable 这一个）
├── evs-broker.service       ← MQTT 服务端（broker，mosquitto）·最先起
├── evs-media.service        ← 进程 1：evs_media
├── evs-comm.service         ← 进程 2：evs_comm（After=/Wants=evs-broker）
├── evs-upgrade.service      ← 进程 3：evs_upgrade
├── evs-rollback.service     ← 兜底回滚（oneshot，由 OnFailure 触发）
└── evs-edgevision.service   ← 历史单进程单元（兼容壳，仅调试；勿与 evs.target 同开）
```

## 1. 装 / 看 / 卸

> **★ 2026-12-04 起是两步**：`layout`（组件闭包 + `current`/`previous` 指针）→ `install`（unit）。
> unit 的 `ExecStart` 指 `<install-root>/current/<组件>/bin/…`，**没有 layout 就没有可执行路径**。

```bash
# ① 布局（不需要 root 也能先看计划）
scripts/deploy/install.sh layout --dry-run
sudo scripts/deploy/install.sh layout                  # 默认 /opt/edgevision，版本取 git tag / 0.1.0

# ② 装（需要 root）：渲染 → 拷 6 个 unit → daemon-reload → enable evs.target → 立刻启动
sudo scripts/deploy/install.sh install

# 只渲染 + systemd-analyze verify，不碰系统（不需要 root）
scripts/deploy/install.sh install --dry-run

# 状态：target + broker + 三个进程 + 1883 实听 + LimitCORE + WorkingDirectory + pgrep
scripts/deploy/install.sh status

# 卸（停服 + 删 unit；数据目录 /var/lib/evs 保留）
sudo scripts/deploy/install.sh uninstall
```

常用选项：`--only broker,media,comm`（只装部分）、`--no-start`（只 enable 不启动）、
`--root DIR`（部署根，默认仓库根）、`--user NAME`（默认 root）、`--data-dir DIR`（默认 `/var/lib/evs`）、
`--platform rk3588`。

## 2. install.sh 到底改了什么
| 动作 | 说明 |
| --- | --- |
| 渲染 `@@EVS_ROOT@@` / `@@EVS_DATA@@` / `@@EVS_USER@@` / `@@EVS_PLATFORM@@` | 单元里不写死路径；`LD_LIBRARY_PATH` 直接落成绝对路径（systemd 的 `Environment=` 不做 shell 展开，写 `$VAR` 会静默失效） |
| `ProtectHome=yes` 自动降级 | 部署根在 `/home/*` 或 `/root/*` 下时该行会挡住二进制读取，脚本自动注释掉 |
| `systemd-analyze verify` | `--dry-run` 与 `install` 都会跑；`SYSTEMD_UNIT_PATH=<渲染目录>:` 让 `Wants=/After=` 能解析到同目录 unit |
| 冲突检测 | `evs-edgevision.service`（历史单进程壳）enabled 时告警 —— 两个都起会抢 RTSP 8550 |
| 启动方式 | 不用 `systemctl restart evs.target`，而是逐个 `restart` 三个 service：target 的 restart 语义会连坐，逐个更可控 |

## 2.5 `layout` 与组件闭包（2026-12-04）

`layout` 负责把 `out/` 的产物变成"可被 `current` 指针寻址"的发布目录：

```
<install-root>/releases/<ver>/media/{bin/evs_media, lib/*.so, version.json}
<install-root>/releases/<ver>/comm/{..., lib/{libcomm_api.so, libcommon_api.so}}
<install-root>/releases/<ver>/upgrade/{..., lib/{libupgrade_api.so, ...}}
<install-root>/current   → releases/<ver>     # 升级只原子换这一个链接
<install-root>/previous  → releases/<ver>     # 出厂预置 = current（第一次升级的回滚点）
```

两条设计取舍：

1. **闭包只算自研 `.so`**（`lib_closure()` = `readelf -d` 递归，命中 `out/lib` 才算）。
   第三方库（mbedtls / mosquitto / mpp / rga / mk_api / freetype / crypto）属于**平台基线**，
   留在 `install/<平台>/lib`，升级不替换它们 —— 否则每个组件的包体都会翻倍。
   实测闭包：media 8 个 / comm 2 个 / upgrade 3 个，总计 **59 MB**。
2. **`out/lib` 不进 `LD_LIBRARY_PATH`**：unit 只写 `current/<组件>/lib:install/<平台>/lib`。
   仓库里的残留旧构建绝不能有机会盖住 release 里的库（否则"升级成功但跑的是旧 `.so`"）。

换指针用 `make_link()`（`ln -sfn` 到临时名 + `mv -T`）；**不要**直接 `ln -sfn` 覆盖目标 ——
那种写法内部是 `unlink` + `create`，中间那一瞬进程找不到库/二进制。

## 3. 单元里每一行为什么这么写

| 配置 | 作用 | 写错的后果 |
| --- | --- | --- |
| `LimitCORE=infinity` | 抬高**服务的 hard limit** | 不写 → hard 通常为 0 → **一个 core 都没有**（`/etc/security/limits.d` 对 systemd 无效） |
| `StartLimitIntervalSec=` / `StartLimitBurst=` **放在 `[Unit]`** | 限制重启风暴 | 放 `[Service]` 会被 systemd 忽略（249 实测：`Unknown key name 'StartLimitIntervalSec' in section 'Service'`） |
| `WorkingDirectory=<root>/out` | 与 `make run-*` 一致 | 配置里的相对路径会按别处解析，启动即失败或读错素材 |
| `TimeoutStopSec=20`（media） | 留时间走 `stop_all → FreeMem` 有序停止 | 太短 → 被 SIGKILL，内存池/编码器未释放（下次启动可能设备忙） |
| `Restart=on-failure`（media/upgrade） vs `always`（comm） | 媒体与升级：自己不退出，崩了才拉起；通信：断线重连是本职 | 全用 `always` → 正常退出也被拉起；全用 `on-failure` → 通信被 kill 后不自愈 |
| `Wants=`（不是 `Requires=`） | 一个进程起不来不阻断另外两个 | 用 `Requires=` → 媒体挂了通信也停，远端直接失联 |
| `ProtectSystem=full`（upgrade） | 首期沙箱：`/usr` 只读 | 直接上 `strict` + `systemctl` 可能在部分 systemd 版本上 D-Bus `Access denied`（见 unit 尾部注释） |
| `Before=evs-media/comm/upgrade`（broker） | broker **先于**三个业务进程就绪 | 只靠 `After=` 写在业务 unit 上也行，但**必须在同一事务**里（`evs.target` 的 `Wants=` 拉 broker）；否则 `Before=/After=` 直接失效 |
| broker 用独立 unit（不塞进 comm） | systemd 只跟踪一个主进程；`Restart=always` 才管得住 broker | 塞进 `ExecStartPre=` → 进程必须前台常驻，`--daemon` 会被判失败；塞成第二个 `ExecStart=` → 挂了 systemd 不知道 |
| broker 的 `log_dest stderr` | 生产由 journald 收；开发态 `run-all.sh` 用 `stdbuf -oL -eL` 重定向 | mosquitto 的 stderr 在**非终端**上是全缓冲：直接 `> file` 会长时间空白（实测运行中 0 字节、退出才冲出） |

## 4. 全栈拓扑

```text
evs.target (WantedBy=multi-user.target)
 ├─ evs-broker.service    mosquitto -c config/mosquitto.conf   （Before= 下面三个 → broker 最先起）
 ├─ evs-media.service     evs_media   config/node.json
 ├─ evs-comm.service      evs_comm    config/comm.json          （After=/Wants=evs-broker.service）
 └─ evs-upgrade.service   evs_upgrade config/upgrade.json       （After=evs-media.service）
       ↑ OnFailure（P4 打开）
 evs-rollback.service      evs_upgrade --rollback --reason=start-limit
```

**为什么 broker 用独立 unit 而不是塞进 `evs-comm.service`**：`Type=simple` 只跟踪一个主进程，
另一个进程挂了 systemd 不知道；`ExecStartPre=` 起的进程必须前台常驻，`--daemon` 又会被认为
「起完就退出」而失败。所以 broker 单独一个 unit，`evs_comm` 保持纯客户端。

**顺序与依赖**：`evs-broker.service` 写 `Before=evs-media/comm/upgrade.service`，
`evs.target` 用 `Wants=` 把 broker 拉进**同一次事务**（否则 `Before=` 不生效）。
`evs-comm.service` 用 `Wants=`（不是 `Requires=`）：broker 挂掉时通信进程**不会被连坐停掉**，
它会按 `reconnect_delay_ms` 指数退避重试，broker 回来后自动连回。

## 5. 为什么不用 `rc.local` / `crontab @reboot`

| 方式 | core | 重启策略 | 日志 | cwd | 依赖顺序 |
| --- | --- | --- | --- | --- | --- |
| systemd unit | ✅ `LimitCORE=infinity` | ✅ `Restart=` | ✅ `journalctl` | ✅ `WorkingDirectory=` | ✅ `After=/Wants=` |
| `rc.local` | ❌ hard limit 默认 0 | ❌ | ❌ 零散 | ❌ 不可控 | ❌ 自己 sleep |
| `crontab @reboot` | ❌ 同上 | ❌ | ❌ | ❌ | ❌ 自己 sleep |

## 6. 目录选择的理由

unit 放 `scripts/deploy/` 而不是仓库根，是为了让「启动（`run/`）/ 采集（`coredump/`）/ 部署（`deploy/`）/ 回归（`tests/`）」职责分开：部署时只需要拷贝/引用 `deploy/`，不影响其他脚本。

## 7. 现状与待办（诚实清单）

| 项 | 状态 |
| --- | --- |
| 6 个 unit + `install.sh` | ✅ 已写；`--dry-run` 本机实测 **6/6 渲染**、`systemd-analyze verify` 0 条项目相关告警（TESTLOG §5.26 三进程版 / §5.33 broker 版） |
| 实装到本机 | ❌ **未执行**（需 sudo 改 `/etc/systemd/system`，属运维动作） |
| `OnFailure=evs-rollback.service` | ⏸ 在 `evs-media.service` 里**注释**：`--rollback` 本身已真实现（T7 覆盖切链回退），但「媒体反复起不来 → 自动回滚」的联调留到 P4 打开 |
| `ExecStartPost=… --on-media-started` | ⏸ 未接线（`evs_upgrade` 子命令已存在），与 `boot_count` 一起做 |
| broker（mosquitto）常驻 | ✅ `evs-broker.service`（`Wants=` 已进 `evs.target`；`Before=` 三个业务 unit；配置 `config/mosquitto.conf`；首期匿名 + `0.0.0.0`，上线前换 `password_file`/`acl_file`/TLS） |
| 上行 bridge（设备 broker → 平台 EMQX） | ⏸ `config/mosquitto.conf` 里只有注释模板，无平台地址/证书 |
| `ProtectSystem=strict` | ⏸ 待 P3 验证 `systemctl` 通过 D-Bus 能调通再换（现在 `full`） |


