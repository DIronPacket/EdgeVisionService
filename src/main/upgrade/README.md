# src/main/upgrade —— 升级进程（`evs_upgrade`，进程 3）

> 定位：应用级升级代理。**一次性动作**（`--check` / `--apply` / `--rollback` / …）与
> **常驻模式**（不带参数 = 订阅 `upgrade/cmd/#` 等命令）共享同一份实现，避免"两条路径逻辑不一样"。
> 升级库（清单/验签/取数/槽位/探活）在 [../../upgrade/README.md](../../upgrade/README.md)；
> 设计与状态机见 [docs/design/DESIGN_UPGRADE.md](../../../docs/design/DESIGN_UPGRADE.md)。

## 1. 构成

| 文件 | 行数 | 内容 |
| --- | --- | --- |
| `main_upgrade.cpp` | 48 | **只做入口**：装崩溃 handler → `ParseArgs` → `Run`。不读配置、不认识 Phase、不碰磁盘 |
| `upgrade_service.h` | 94 | `CliAction`（8 种动作）+ `Options` + `ParseArgs` / `Usage` / `Run` |
| `upgrade_service.cpp` | 长 | **状态机真源**：读配置 → Phase 推进 → 上报 → 有序退出 |
| `CMakeLists.txt` | 34 | 只链 `common_api` + `comm_api` + `upgrade_api` + `-rdynamic` |

入口为什么这么薄：回滚要能被 systemd 的 `OnFailure` 拉起，`boot_count` 计数由 `ExecStartPost`
一次性调用完成 —— 一次性动作必须能在**不建通道、不占端口**的前提下跑完。

## 2. 八种动作（`CliAction`）

| 参数 | 动作 | 用途 |
| --- | --- | --- |
| （无） | `kDaemon` | 常驻：订阅 `upgrade/cmd/#` 等命令 |
| `--check` | 只到 CHECKING | 拉清单 + 验签 + 兼容性判定，**不下包** |
| `--apply` | 一条龙 | check → download → verify（骨架期曾止步于 STAGING） |
| `--rollback` | 回滚 | 手工 / `OnFailure` 触发，原因带进上报 |
| `--on-media-started` | `boot_count += 1` | `evs-media` 的 `ExecStartPost`，用于判"启动成功" |
| `--verify=<清单>` | 本地验签 | 发布机自检，不联网 |
| `--status` | 打印状态 | 槽位 + 状态文件 + 剩余空间 |
| `--gen-abi-stamp=<目录>` | 写 ABI 戳 | 给组件目录算 `abi.json`（发布侧 layout 用） |

常用选项：`--dry-run`（只打印计划，不落盘/不下载/不切链）、`--reason=<原因>`、
`--proto-ver=N`、`--component[-version]=`。

退出码：`0` 成功 / `1` 参数或配置错 / `2` 动作失败（原因码见上报的 `code` 字段）。

## 3. 用法

```bash
./out/bin/evs_upgrade                          # 常驻（依次找 config/upgrade.json、../config/upgrade.json）
./out/bin/evs_upgrade --status                 # 看槽位与状态文件
./out/bin/evs_upgrade /data/edgevision/config/upgrade.json --check
make run-upgrade ARGS="--check"
```

## 4. 实现要点

1. **崩溃 handler 最早装**：升级进程崩了等于"设备停在半路"，所以 `main` 第一段就装；
   service 在每次阶段推进时 `SetCrashTag("upgrade_phase", …)`，现场报告直接能看到停在哪个阶段。
2. **收包只入队、主线程执行**：与媒体进程同一条纪律（comm 回调里不做重活）。
3. **只链三个库**：不碰 `pipeline_api` / `platform_api`，故障域最小；也不加载 MPP/FreeType。
4. **状态可观测**：`--status` 与状态文件是排障第一入口，写日志前先看它。

## 5. 已知限制

1. 常驻模式依赖 MQTT broker；broker 不在时只能靠命令行动作（`--check` / `--rollback`）。
2. `--apply` 的完整成功路径依赖 `systemctl` 白名单与 `health_check` 探活，**需要部署环境配合**
   （沙箱验证见 `scripts/tests/run_t7_upgrade.sh`）。
3. ABI 戳只覆盖 ELF64 的 `DT_NEEDED` / 导出符号，非 ELF 资产（模型/配置）不参与。
4. 没有灰度/分批：一次命令升级一台上报一台。
