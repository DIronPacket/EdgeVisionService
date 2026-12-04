# src/upgrade/ —— 升级对象库（`libupgrade_api.so`）

> 方案的**唯一权威**是 [../../docs/design/DESIGN_UPGRADE.md](../../docs/design/DESIGN_UPGRADE.md)。
> 本文件只讲「代码里现在有什么、哪些还是桩、怎么用」，以及踩过的坑。

## 1. 现状（2026-11-15 骨架落地；**2026-12-04 起解包/校验/停起/帧率已补齐，见 §6**）

```text
src/upgrade/                      → out/lib/libupgrade_api.so
├── upgrade_types.{h,cpp}         Phase(11) / ErrorCode(16+1) ↔ 字符串；状态持久化结构
├── manifest.{h,cpp}              manifest.json 解析 + semver + 兼容性/防降级 + 路径穿越拦截
├── verifier.{h,cpp}              SHA-256；Ed25519 验签（PEM / 32 字节裸公钥）；OpenSSL 版本自检
├── fetcher.{h,cpp}               file / http(s) 取数（curl 子进程，不走 shell）；.part + 重试退避
├── slot_manager.{h,cpp}          releases/current/previous + 原子写（fsync 文件 + fsync 目录）+ 水位
└── health_check.{h,cpp}          RTSP URL 解析 + TCP 端口探活（帧率/首帧是桩）
```

进程入口在 [`../main/upgrade/`](../main/upgrade/)（`evs_upgrade`）。

> **库边界**：`libupgrade_api.so` 链 `common_api` + `OpenSSL::Crypto`，**不链** `frame_pool_api` / MPP / FFmpeg / ZLM；T8（`scripts/tests/run_t8_deps.sh`）断言守住。

| 能力 | 状态 |
| --- | --- |
| 状态机 / 事件上报 / 命令分发 / `boot_count` / 审计日志 | ✅ `src/main/upgrade/upgrade_service.cpp` |
| 清单解析、字段校验、semver、hw/abi/降级/min_from 判定 | ✅ |
| Ed25519 验签（先验签后解析）、SHA-256 | ✅ |
| 取清单 / 取包（`file` 与 `http(s)`，断点续传、重试、`.part` 原子改名） | ✅ |
| 槽位原子切换 / 状态原子持久化 / 磁盘水位 | ✅ |
| 健康检查：端口探活 | ✅ |
| 解包（`ExtractPackage`）、逐文件校验（`VerifyStagedFiles`） | 🚧 桩 → `E_NOTIMPL` |
| `systemctl` 停/起/查（`ControlService`） | 🚧 桩 → 返回 false + 说明 |
| 旧版本清理（`PruneOldReleases`） | 🚧 桩 |
| 首帧 / 帧率（`CheckFps`） | 🚧 桩（ffprobe 路径见配置 §7.1） |
| 轮转恢复（掉电后按 `state/upgrade.json` 续做） | 🚧 未接（设计 §6.4 矩阵已写） |

**骨架的诚实性约束**：桩一律 `return false` + `E_NOTIMPL` + 说明，**绝不假装成功**。
所以 `--apply` 现在必然停在 STAGING 并以 `E_NOTIMPL` 收尾，`--rollback` 在切链前就
因「控制不了服务」而中止（不会留下「链切了但服务没起」的半死状态）。

## 2. 关键实现约束（改代码前必读）

1. **先验签、后解析**：`manifest.json` 的原始字节先过 Ed25519，再 `ParseManifest`。
   验签口径是 `openssl pkeyutl -sign -rawin`（Ed25519 内部已做 SHA-512，**不要再 prehash**）。
2. **取数不经 shell**：`fork` + `execvp` + `waitpid`，`curl -fsSL -m <timeout> -o <dst>.part [-C -]`。
   失败分类：`22 → E_HTTP`，`33 → 删 .part 重下一次全量`（远端不支持 Range），其余（6/7/28/35/56/127…）`→ E_NET`。
   ★ **`-C -` 的前提是「远端文件没变过」**（Range 只保证偏移不保证内容）→ 校验失败必须**删 `.part`**
   整包重下，否则毒化自持（§7.9、BUG_CASES §2.33）。子进程 `fork` 后须 `prctl(PR_SET_PDEATHSIG, SIGKILL)`。
3. **任何落盘都先 `.part` / `.tmp`，再 `rename`**，并 `fsync` 文件与目录；`AtomicSymlink`
   先 `symlink(tmp)` 再 `rename`，**不要先 unlink**（中间窗口设备不可用）。
4. **换链顺序**：先写 `previous`（指向老版本），再换 `current`；反序在掉电时无法回滚。
5. **公钥缺失 = 拒绝一切升级**（`E_SIG`），不允许「跳过验签」的降级路径。
6. **路径安全**：`files[].path` 拒绝绝对路径与 `..`（解包器将来照此校验，防穿越）。
7. **OpenSSL 必须用 `install/<平台>` 那份**（3.5.4，系统是 3.0.2）。`src/upgrade/CMakeLists.txt`
   默认把 `OPENSSL_ROOT_DIR` 指过去，并在 configure 时打印头/库路径与版本；
   进程启动时再打印「编译期 / 运行期」两行版本——不一致即头库错配。
8. **C++14**：不用 `std::optional` / `if constexpr` / 结构化绑定。

## 3. 公开 API 速查

```cpp
// 清单
evs::upgrade::Manifest m; evs::upgrade::ErrorCode code; std::string err;
evs::upgrade::ParseManifest(text, &m, &code, &err);          // 只校验字段，不验签
evs::upgrade::CheckManifest(m, ctx, &code, &err);            // hw/abi/降级/min_from（§5.5）
evs::upgrade::CompareVersion("1.4.10", "1.4.9");             // 1；非法版本返回 2

// 验签 / 哈希
evs::upgrade::VerifyManifestSignature(pub, "manifest.json", "manifest.sig", &err);
evs::upgrade::Sha256File(path, &hex, &err);
evs::upgrade::OpenSslCompileTimeVersion();                   // vs OpenSslRuntimeVersion()

// 取数
evs::upgrade::Fetcher f(cfg);                                // cfg.type = file|http
f.FetchToString("manifest.json", &text, &code, &err);
f.FetchToFile("evs-app-1.4.2-rk3588.tar.gz", dst, &code, &err);

// 槽位
evs::upgrade::SlotManager slots({install_root, data_root, 2, 256});
slots.EnsureLayout(&err);
slots.ReadCurrentVersion(&ver, &err);                        // 无指针 → 空串 + true
slots.SwitchCurrent("1.4.2", /*keep_previous=*/true, &err);  // 原子
slots.WriteState(st, &err); slots.ReadState(&st, &err);
```

## 4. 验证

```bash
bash scripts/tests/run_t7_upgrade.sh          # 单元+CLI 264 项，全 PASS
make run-upgrade ARGS="--status"              # 看真实配置下的槽位/状态
make run-upgrade ARGS="--verify=/tmp/manifest.json"   # 发布机自检：只验签
```

记录见 `docs/history/TESTLOG.md` §5.25（L2）。

## 6. P2/P3 已补齐（2026-12-04）：解包 / 逐文件校验 / 晋升 / 清理 / 多服务事务 / 帧率

这一节记录**骨架桩被替换成真实现**的那一轮。设计依据仍是 `docs/design/DESIGN_UPGRADE.md`
§6.2（STAGING）/ §6.3（原子性）/ §7.1（健康判据）/ §7.3（回滚）。

### 6.1 新增文件

| 文件 | 职责 | 关键点 |
| --- | --- | --- |
| `proc_util.{h,cpp}` | 非交互子进程执行（`tar` / `systemctl` / `ffprobe` 共用） | **不经 shell**（杜绝注入口）· 超时先 SIGTERM 到**进程组**（子进程 `setpgid(0,0)`）· 2 s 后 SIGKILL · 输出合并+截断 |
| `service_control.{h,cpp}` | systemd 白名单 + 事务化停起 | 白名单两道（`evs-*.service` 命名规则 + `services.allowed` 名单）· `StopAll` **逆序**停且失败自动反补 · `StartAll` 正序起且失败自动停回 |

### 6.2 四个桩的落地口径

| 动作 | 实现 | 失败码 |
| --- | --- | --- |
| `ExtractPackage` | `tar -xf`（**不带压缩字母**，GNU tar 自动识别）解到 `.staging/<ver>.tmp` → 若包内有 `payload.tar.gz` 就地再解一层并删除 → **拒绝一切非普通文件**（符号链接/设备/FIFO）→ 逐文件 `fsync` + 逐目录 `fsync` → `rename` 到 `.staging/<ver>` | `E_APPLY` / `E_SPACE` |
| `VerifyStagedFiles` | 每个 `files[]` 条目：存在 + 普通文件 + sha256 一致 + `mode` 一致（不一致就 `chmod` 再验）→ **白名单**：包里不许有清单外文件（`manifest.json`/`manifest.sig`/`version.json` 例外） | `E_HASH` / `E_SCHEMA` / `E_APPLY` |
| `PromoteStaged` | `.staging/<ver>` → `releases/<ver>`（同一文件系统 `rename`，原子） | `E_APPLY` |
| `PruneOldReleases` | 保留集 = `{current, previous} ∪ 最新 keep_versions 个`；**current/previous 永不删**（写死在代码里）；顺手清 `.staging/*.tmp` | 尽力删除，有失败则 `false` + 第一条错误 |
| `ControlService` | 翻译成 `ServiceController` 的 `stop/start/restart/is-active` | 见上表 |
| `CheckFps` | `ffprobe -rtsp_transport tcp -count_frames -read_intervals %+N` → `fps = 帧数 / N`，与 `health.min_fps` 比 | 不健康 + `detail` 说明原因 |

### 6.3 ACTIVATING 的顺序（不可交换）

```
① StopServices()      逆序停（comm → media）；失败 → 直接放弃，**不切链**
② SwitchCurrent(ver)  一次 rename；失败 → 把服务起回原样
③ StartServices()     正序起；失败 → DoRollback（回滚自带"控制不了服务就不切链"防护）
④ HealthChecker::CheckAll()   TCP 探活 + ffprobe 帧率；不健康 → DoRollback
⑤ PruneOldReleases()  非致命（下次启动重试）
⑥ RestartSelfDeferred()  `systemctl restart --no-block evs-upgrade.service`
```

为什么 ①失败必须放弃：切了链但进程没停，会变成「链指向新版本、进程还是旧版本」的半死状态，
比升级失败更难收拾。

### 6.4 配置新增字段（`config/upgrade.json` 的 `services` 段）

| 键 | 含义 |
| --- | --- |
| `units[]` | **启动顺序**（第一项先起）；停服 = 逆序。空则退化用 `media` 单服务（老配置兼容） |
| `allowed[]` | `systemctl` 白名单；空则退化成 `units` 自身。**缺了它等于给了一个任意 unit 控制器** |
| `systemctl_bin` / `tar_bin` | 走 PATH 或写绝对路径（systemd 单元的 PATH 与交互 shell 不同） |
| `stop_timeout_sec` / `start_timeout_sec` | 单服务超时（外圈 `+5s` 余量给 systemd 自己先放弃） |
| `restart_self` | 整包升级 COMMIT 后是否重启自己（`--no-block`，因为阻塞 restart 会与我们互相等到超时） |

### 6.5 部署形态（组件闭包，与此库强耦合）

`scripts/deploy/install.sh layout` 生成

```
<install-root>/releases/<ver>/{media,comm,upgrade}/{bin,lib}
<install-root>/current   → releases/<ver>      # 原子换它 = 三个进程下次启动即新版本
<install-root>/previous  → releases/<ver>      # 出厂预置 = current（第一次升级就有回滚点）
```

unit 的 `ExecStart` 指向 `<install-root>/current/<组件>/bin/evs_<组件>`，
`LD_LIBRARY_PATH` 只含**该组件的自研库闭包** + `install/<平台>/lib`（第三方平台基线）。
闭包由 `readelf -d` 递归算（`install.sh::lib_closure`），实测：media 8 个 .so / comm 2 个 /
upgrade 3 个，总 59 MB。

## 7. M3 已补齐（2026-12-04）：单组件升级 + `abi_stamp` 门禁 + `E_DEPS` 闭包检查

设计口径见 `docs/design/DESIGN_UPGRADE.md` §12.3（为什么这样设计），这里只写**怎么用 / 边界在哪**。

### 7.1 新增文件

| 文件 | 职责 | 关键点 |
| --- | --- | --- |
| `elf_abi.{h,cpp}` | 只读解析 ELF64-LE 的 `DT_NEEDED` 与 `.dynsym` 导出符号 | **不开子进程、不 `dlopen`、不 mmap 执行**；非 ELF 返回 `false`（= 不参与判定，不是"检查失败"）；导出符号排序去重（戳要可复现） |
| `abi_stamp.{h,cpp}` | 算/存/读 `<组件目录>/abi.json` | `sha256(component\|proto_ver\|libs\|non_elf\|exports\|headers)`；`non_elf>0` 表示有文件解析失败 → 戳不可信 |

`slot_manager` 新增：`PromoteComponentStaged` / `HardLinkTree` / `CheckClosure` /
`CheckAbiRequirements` / `CheckOwnAbiStamp`。

### 7.2 单组件包（`kind=component`）怎么升

```
① ExtractPackage     .staging/<ver>（包里只有本组件内容，例：<comp>/{bin,lib}）
② VerifyStagedFiles  逐文件 sha256 + mode + 白名单（同整包）
③ PromoteComponentStaged
     <comp>  ← .staging/<ver> 整目录 rename
     其余组件 ← releases/<previous>/<comp> 硬链接克隆
     version.json 记每组件来源：package / hardlink / absent
④ CheckOwnAbiStamp   清单 abi_stamp ?= 装好的 abi.json
⑤ CheckAbiRequirements  清单 requires[] ?= release 内各组件 abi.json
⑥ CheckClosure       DT_NEEDED 里命中 own_lib_prefixes 的必须在 release 内或 platform_lib_dirs
⑦ 之后与整包相同：切链 → 起服 → 健康检查 → 清理
```

**前置条件全部在动盘之前验收**（`PromoteComponentStaged` 的第一段）：暂存区一旦 `rename` 就被消耗，
事后回退找不回来 —— 见 BUG_CASES §2.31。

### 7.3 发布侧：生成 `abi.json`

```bash
# 给一个组件目录算戳（目录里应有 lib/*.so；公开头单独给）
./out/bin/evs_upgrade --gen-abi-stamp=/opt/edgevision/releases/1.4.2/comm \
    --component=comm --proto-ver=0 --headers=src/comm/protocol
# → 写 /opt/edgevision/releases/1.4.2/comm/abi.json，stdout 最后一行是戳（可直接塞进清单）
```

`scripts/deploy/install.sh layout` 会自动对每个组件调一次；`component_abi_inputs()` 显式列出
「组件 → 公开头目录 + proto_ver」——**故意不自动扫 `src/`**（扫全仓会让一次无关注释改动就改掉戳）。

### 7.4 清单新增字段（全部选填，老清单行为不变）

| 字段 | 含义 | 拒绝条件 |
| --- | --- | --- |
| `kind` | `full`（默认）/ `component` | 其他值 → `E_SCHEMA` |
| `component` | `kind=component` 必填 | 缺失 / 含 `..` / 非法字符 → `E_SCHEMA` |
| `proto_ver` | 组件间协议版本（进戳），0 = 未声明 | 负数 → `E_SCHEMA` |
| `abi_stamp` | 本包所属组件的 ABI 戳 | 非 64 位十六进制 → `E_SCHEMA` |
| `requires[]` | 依赖的其他组件 `{component, abi_stamp}` | 缺 `abi_stamp` / 指向自己 → `E_SCHEMA` |
| `component_version` | **组件自己的**版本（3~5 段纯数字，不带构建戳）；设备侧按它判重 | 非 3~5 段数字 → `E_SCHEMA`；缺失 → 跳过判重（老包兼容） |

### 7.5 配置新增（`config/upgrade.json`）

| 键 | 含义 | 缺省行为 |
| --- | --- | --- |
| `components[]` | release 里的组件全集（必须与 `layout` 拼出的目录一致） | 空 = 不允许组合式晋升 |
| `own_lib_prefixes[]` | 哪些 `DT_NEEDED` 算自研库（`E_DEPS` 只判这些） | 空 = 用内置默认表 |
| `platform_lib_dirs[]` | 平台基线库目录（第三方 `.so`） | 空 = 第三方库也必须进 release 内 `lib/` |
| `abi.require_stamp` | 缺 `abi.json` 是否算失败 | `false`（存量布局还没有 `abi.json`；产线建议 `true`） |

### 7.6 边界（别指望它替你做的事）

- **不判"协议语义是否兼容"**：`proto_ver` 只是被哈希进去的整数，语义靠发布纪律（改协议必改它）。
- **不判符号版本/结构体布局**：`exports` 只比名字不看签名；结构体布局变化靠 `headers_sha256` 间接兜住。
- **跨机一致性未实测**：x86 发布机算的戳要在 aarch64 板端被认，前提是同一套 `.so` + 同一份头；
  目前只在 aarch64 上跑过。
- **硬链接的前提是同一文件系统**：`releases/` 与 `.staging/` 必须在同一分区（`ReleasesRoot` 与 staging
  都在 `install_root` 下，天然满足；改布局时要重新确认）。
- `require_stamp=true` 时**存量布局**（无 `abi.json`）一律被拒 → 上线前先重新 `layout` 一次。

### 7.7 远程命令通道（四条命令 · 收尾语义）

`evs_upgrade` 常驻时自己订阅 `evs/v1/upgrade/cmd/#`（不依赖 `evs_comm`），所以远程升级 =
往 broker 发一条 JSON 命令，手工步骤见 `docs/ops/COMMANDS.md` §12.6。

| 命令 | 语义 | 结束后的 `phase` |
| --- | --- | --- |
| `check` | 只读：拉清单 + 验签 + 比版本/hw/abi（组件包还会做 ABI 预检，见 §7.2 ⑤） | `IDLE`（并补发 `evt/done`，`to` = 新版本） |
| `download` | 只下载 + 校验，不切换（预取） | `IDLE` |
| `apply` | 下载 → 校验 → 解包 → 晋升 → 门禁 → 停起 → 健康检查 | `COMMITTED` / `FAILED` / 回滚后 `FAILED` |
| `rollback` | 切回 `previous` | `FAILED`（`rolled_back=true`） |

- payload 里 `action` 优先；不带就按主题最后一段路由（`…/cmd/apply` → `apply`）。
- 同一时刻只允许一个动作：`check`/`download` **结束后必须回 `IDLE`**，否则后续命令全被
  `E_BUSY` 拒（这是 2026-12-04 修掉的 B32，见 BUG_CASES §2.32）；`force:true` 可越过该判定。
- 云端只应以 `evt/done` / `evt/failed` 判定结果（`progress` 只表示阶段推进，`percent` 自 2026-12-04 起是真实百分比：http(s) `0…99`、`100` 在校验通过后，见 §7.9）。

### 7.8 OTA 工具集与一键演练（`src/upgrade/toolkit/`，2026-12-04；原名 `examples/`）

「怎么造一份能真升的包、怎么在另一台机器上跑一遍」这条链以前只存在于临时脚本里。
现在收进 `toolkit/`，三个入口：

| 脚本 | 做什么 | 产物 |
| --- | --- | --- |
| `toolkit/build_packages.sh` | 调 `install.sh layout` 铺一份 release → 打成**整包 + 每个组件各一包** → 写 `manifest.json` → Ed25519 签名 → 公钥自检 | `toolkit/payloads/dist/<ver>/{full,media,comm,upgrade}/` |
| `toolkit/run_upgrade.sh` | 拿包跑一次升级：`full` / `single <组件>` / `check` / `rollback` / `status` | 沙箱目录 + `last_run.log` + 状态文件 |
| `toolkit/mqtt_upgrade.sh` | **只当 MQTT 客户端**：`--broker HOST:PORT` 发 `cmd/<action>` + 收 `evt/#`，打印阶段与终态 | 无（不造包、不铺沙箱、不需要本机二进制） |

`mqtt_upgrade.sh` 是"只想远程给一台设备升级"时的最短路径（`run_upgrade.sh --mode mqtt`
是它的超集：还要管造包/沙箱/真机）。payload 字段与 `Session::OnFrame` 的解析逐字对齐 ——
`{"action":"check|download|apply|rollback","url":"<可选包地址>","reason":"<回滚原因>","force":true}`；
退出码 `0` = `evt/done`（含"已是最新"；主动 `rollback` 成功也算）、`2` = `evt/failed`、
`3` = 超时没等到终态、`1` = 用法/环境错。
四个动作**都会发终态事件**（`download` 成功也发 `evt/done`，2026-12-04 补，此前只有本地日志 →
远程只能等满超时，见 BUG_CASES §2.34）。

三种模式（`--mode`）：

- **`sandbox`（默认）**：自建隔离的 `install_root` / `data_root`（`payloads/sandbox/`），
  `services.systemctl_bin` 换成 `/bin/true`、`source.base_url` 用 `file://`、`comm.protocol=none`。
  **不需要 root、不碰本机任何服务**，但下载/验签/解包/逐文件校验/晋升/硬链接组合/切链/回滚全是真的。
  沙箱基线版本用 `--baseline`（默认 `0.9.0`）现铺一份，与包同源 → ABI 戳一致，
  单组件升级的 `requires` 门禁是真在比。
- **`mqtt`**：本机 `python3 -m http.server` 发包装，`mosquitto_pub` 往设备发
  `cmd/check` / `cmd/apply`，`mosquitto_sub` 等 `evt/done` / `evt/failed`。
  注意**命令里的 `url` 只能覆盖包地址**，清单/签名永远按设备 `source.base_url` 取
  （`DoCheck`/`DoDownload`），所以脚本会把要改的那一行原样打印出来。
- **`real`**：用仓库 `config/upgrade.json` 跑真升级（要 root，会真停服/起服）。

`sandbox` / `real` 都要求本机有 `out/bin/evs_upgrade` —— 升级动作（验签/解包/晋升/切链/回滚）
全在那个二进制里，脚本只铺环境，少它就是没东西可跑。`out/` 不入库，所以新克隆/新机器
要先 `make upgrade`（或 `make proc`）。两个脚本默认**只报错 + 打印该敲的命令**，
加 `--build` 才让脚本自己编（日志 `payloads/build.log`，只编 target、不改 `EVS_PROCESS`）。
`--mode mqtt` 不需要本机二进制：命令发给设备、由设备上的 `evs_upgrade` 执行。

产物结构 = 部署布局，**按进程分目录**（这是 `ExtractPackage` → `PromoteStaged` 直接 rename 的硬要求）：

```text
full 包                      单组件包（以 comm 为例）
  media/bin/evs_media          bin/evs_comm
  media/lib/*.so               lib/*.so
  media/{version,abi}.json     version.json / abi.json
  comm/...  upgrade/...
```

限制（脚本里也写了，别忽略）：

- 沙箱没有真视频流 → 健康检查必然失败 → **自动回滚**。脚本把这个终态视为"按预期拦截"
  （数据面已跑通），要看 `COMMITTED` 必须 `--mode real --rtsp <真流>`。
- 演示私钥由脚本自动生成到 `payloads/keys/`（`git` 忽略）。**真实发布必须 `--key` 指定离线私钥**，
  公钥装到设备 `/etc/evs/ota_ed25519.pub`。
- 包名固定 `evs-app-<version>-<hw>.tar.gz`（`DoDownload` 的默认规则），所以四个 target 必须
  分目录各自当一个 `base_url`。



### 7.9 下载层四条硬化（2026-12-04）：真实进度 / 不留孤儿 curl / `.part` 毒化与 Range 不支持自愈

**为什么会有这一节**：`-C -` 续传本身没问题，问题在**它的前提没人校验**。
HTTP Range 只保证「从第 N 字节给剩下的」，不保证「这 N 字节属于同一个版本」；
代码把「`.part` 存在」当成「可以续」，于是远端换包 / 残留旧包时拼出「半旧半新」，
长度可能对、sha256 一定不对 —— 而校验失败又不删 `.part`，就变成**自持的永久失败**。

| 能力 | 实现位置 | 口径 / 边界 |
| --- | --- | --- |
| **真实进度** | `fetcher.h::ProgressFn(done_bytes)`；`fetcher.cpp::RunCurl` 用 `waitpid(WNOHANG)` + 200 ms 轮询 `stat(.part).st_size`；`upgrade_service.cpp::DoDownload` 换算 `percent` | 只覆盖 http(s)（file:// 是内存拷贝，不回调）；**上限 99**，100 留给校验通过之后；两级节流（采样 + 百分比真变才发），重下时归 0。**不解析 `curl --progress-bar`**：终端控制序列、格式随版本漂 |
| **不留孤儿 curl** | `fetcher.cpp::RunCurl`：`fork` 后 `execvp` 前 `prctl(PR_SET_PDEATHSIG, SIGKILL)` | 父进程被 `kill`/`systemctl stop`，curl 立刻被内核收掉；`.part` 原地保留当续传点（半成品是合法状态） |
| **`.part` 毒化自愈** | `upgrade_service.cpp::DoDownload`：「下载 + 校验」最多**两轮**循环，size / sha256 不符 → 删包 + 删 `.part` → 整包重下 | **只允许一次**（不做无限重试，避免流量计费被放大）；两轮都错才 `E_HASH` |
| **Range 不支持自愈** | `fetcher.cpp::FetchHttpOnce` 遇 curl **33** 且 `.part` 在 → 打印原因、删 `.part`、递归一次全量下载（`allow_range_restart=false` 防递归）；`MapCurlExit` 补 `case 33` 文案 | 代价是**一次全量流量**；只在「删了 `.part` 仍 33」时才会把 33 当错误上报 |

**给调用方的接口变化**：`FetchToFile` / `FetchLocationToFile` 末尾多一个**带默认值**的
`const ProgressFn &progress = ProgressFn()` → 已有调用点一字不改（T7 的 `TestFetcher` 零改动）。

**实测**（TESTLOG §5.58，沙箱 + 自建 Range 服务 + `python3 -m http.server`）：
file:// 回归 `percent` 只有 `0/100`；http 限速下 `0 5 10 … 99` 每 200 ms 一条、0 只发一次；
毒化 `.part`（预置 40%）首条进度 `percent:39` → `丢弃 …part 后整包重下一次` → 第二轮通过；
`kill -9` 后 `pgrep curl` 归零、`.part` 停在 851,968 B 不再增长；
Range 不支持场景从 **rc=2 永久失败 → rc=0 自愈**；T7 **247 项全 PASS / 0 失败**（该轮口径；当前 264 项，见 TESTLOG §5.60）。

**仍没做的**：① 没有中途取消接口（`source.timeout_sec` 是唯一中断手段，或外部 `kill`）；
② 只报已落盘字节，没有速率 / 剩余时间；③ 证书仍是系统 CA，无 pinning / mTLS（DESIGN §5.6 方案 B）。


### 7.10 每个进程一个版本号：组件版本 + 设备侧判重（2026-12-04）

**为什么需要**：整包版本带构建戳（`1.00.00.20261204.210618`），而戳标识的是「**这一批二进制**」：
重编一次变一次、纯打包不变（§7.11）。所以整包版本回答不了「组件有没有改」—— 只重编了 comm，
整包戳也变，media 一个字节没动；换台机器全量重建，戳同样变，内容可能完全一样。
**判重需要一个不带戳的版本号**：组件代码没变，它的版本就不动 → 设备 18 ms 收尾，
不下载 8.4 MB、不停服务、不切链。

**两级版本，分工明确**

| 版本 | 记在哪 | 谁维护 | 有没有构建戳 | 用途 |
| --- | --- | --- | --- | --- |
| 整包 release 版本 | `.version` | 人工（`make package` 写回） | **有**（`.日期.时分秒`，**编译时**生成 → §7.11） | 目录名 `releases/<ver>/`、包名、防降级比较 |
| 组件版本 | `.versions`（新，入库） | 人工，一组件一行 | **无** | 设备侧判重、`abi.json`、`version.json`、上报 |

```
# .versions（仓库根）
media=1.00.00
comm=1.00.00
upgrade=1.00.01
```
`make package COMP_VERSIONS="media=1.02.01,comm=1.01.03"` 可临时覆盖并写回 `.versions`
（与 `.version` 同构：下次不用再传）。

**三处落地**（都跟着组件目录走，硬链接组合与回滚时自动跟随，不需要额外映射表）

| 载体 | 内容 | 谁写 |
| --- | --- | --- |
| `<comp>/abi.json` | `version` = 组件版本，**不参与 stamp 哈希** | `evs_upgrade --gen-abi-stamp --component-version=` |
| `<comp>/version.json` | `version` = 组件版本，`release` = 整包版本 | `install.sh layout --versions` |
| 组件 `manifest.json` | `component_version`；`full` 包另带 `components{media,comm,upgrade}` | `tools/manifest.py`（`COMP_VER`/`COMPONENTS_VER`） |

★ **版本号为什么不进 ABI 戳**：戳回答的是「这批代码导出了什么」，版本号回答的是「这批代码
叫什么」。把名字算进契约，会出现「只改了版本号，ABI 门禁突然说 media 不匹配」的荒谬故障
（`abi_stamp.h` 的 `AbiStamp::version` 注释）。

**设备侧判定**（`manifest.cpp::CheckManifest`，单组件包）

```
组件版本 == 设备已装  → E_DOWNGRADE + "组件版本未变"
                        → 上层幂等收尾：evt/done result=up-to-date，不下载/不切链
组件版本 <  设备已装  → E_DOWNGRADE（allow_downgrade=false）
组件版本 >  设备已装  → 正常走下载 → 切链 → 健康检查
设备侧读不到（老包）  → 跳过判重，退化成只看整包版本（行为与 2026-12-04 之前一致）
```

⚠ 两个必须记住的坑：
1. **判定位置在整包 `cmp` 之前**。整包版本带编译戳，重打包出来的版本几乎总是 ≥ current
   （同一份二进制重复打包则**相等**）—— 整包比较先命中，后面的组件版本检查就永远轮不到，
   而「这个组件到底改了没」只有组件版本知道。
2. **`ReadComponentVersion` 只读 `abi.json`，绝不回退读 `version.json`**。老包的 `version.json`
   存的是**整包版本**（带戳），拿它跟新清单的组件版本比 → 零填充比较得出「设备已装更新」→
   正常升级被判组件降级而拒装。宁可「读不到就跳过」，也不能误拒。

**排障**：`evs_upgrade --status` 新增一行
`component_versions: media=1.00.00 comm=1.00.00 upgrade=1.00.01（release …）`；
老包显示 `unknown`（不是报错）。`evt/done` / `evt/progress` 的 `from/to` 一律是**本轮现读**的
设备版本（见 BUG_CASES §2.36：曾出现上报用持久化残值的问题）。

**实测**（2026-12-04）：组件版本相同 → 判重命中，`duration_ms=18`、无下载、无切链；
组件版本 +1 → 正常下载 8.4 MB → 切链 → 沙箱无真流 `E_HEALTH` 自动回滚。T7 **264 项全 PASS**
（TESTLOG §5.60）。

**只打包一个组件（最常用路径）**

```bash
make package ONLY=media                                  # 只出 media 包，版本沿用 .versions 三行
make package ONLY=media COMP_VERSIONS="media=1.00.02"    # 只升 media，其余两行保留
bash src/upgrade/toolkit/build_packages.sh --only comm --component-versions comm=1.00.01  # 绕过 make
```

- `ONLY=` 逗号可多选；不给 = `full + media + comm + upgrade` 全打。
- ★ `COMP_VERSIONS` / `--component-versions` 是**增量**语义（只写要改的）：写回 `.versions` 走
  **合并**（未提到的键不动），命令行没提到的组件会按 `.versions` **补齐**并打一行日志。
  这个坑见 BUG_CASES §2.37 —— 早先的实现是 `>` 覆盖 + 空即跳过，结果是「改一个、另外两个
  的 `component_version` 静默消失」，判重从「18 ms 收尾」悄悄退回「每次都重下」。
- 即使只打一个组件，`layout` 仍要三个进程都编出来：单组件清单的 `requires[]` 写的是另外两个
  组件的 ABI 戳，那两份 `abi.json` 只能现算（`--build` 可让脚本自己补编）。
- 打完整包后可直接演练：`src/upgrade/toolkit/run_upgrade.sh single media`。

### 7.11 构建戳：跟着**编译**走，不跟着打包走（2026-12-04）

**语义**：`packages` 的名字 = `语义版本.构建戳`，例如 `1.00.00.20261204.210618`。
戳存在仓库根 `.build_stamp`（**本机状态，已 gitignore**），由 `make` 的 `stamp` target 维护：

| 你做了什么 | 戳 | 打出来的包名 |
| --- | --- | --- |
| 改了代码 → `make` | **变**（产物 mtime 比戳新） | 新包名 |
| 只在没改代码时 `make` | 不变（打印「产物未变，构建戳保持」） | 不变 |
| `make package` × N（**不重新编译**） | 不变 | **同一个包名**，`dist/` 原地覆盖 |
| `make media` / `comm` / `upgrade` 只编一个 | 重编了那个就变 | 新包名 |

**为什么要这样**：早先戳是在 `make package` 里 `date` 现算的，于是同一份二进制（一个字节都没重编）
反复打包会得到 N 个不同版本号 —— 「稳定版本反复打包」（重跑演练、换 `base_url`、补发签名）
每次都让设备当新版本重装一次 8.4 MB，判重形同虚设。改成编译时生成后：**二进制没变，版本号就不变**，
设备侧整包 `cmp == 0` 直接幂等收尾。

**要「只改配置 / 只重发」也出新版本**：显式升语义版本 —— `make package VERSION=1.00.01`
（写回 `.version`，下次不用再传）。不要靠「重新打包」来造版本号，那正是本次要消灭的行为。

**实现要点（改的人容易踩的三个地方）**

1. `BUILD_STAMP ?= $(shell cat $(STAMP_FILE))` 必须**递归展开**（`?=`），不能 `:=`。`:=` 在解析
   Makefile 那一刻就定型，读到的是上一轮 build 之前的旧戳 —— `make package` 里 `package: build`
   刚刷完戳，用 `:=` 会拿到刷之前的，包名与内容错配。
2. `stamp` 判定依据是 `out/bin/evs_*` + `out/lib/lib*.so` 的 **mtime**；所以**单进程编译
   （`make media`）也必须调 `stamp`**，否则「只编 media 再打包」= 二进制变了、版本号没变 → 设备误判重。
3. `package` 依赖 `build`（增量，无改动 2–4 s）：保证「包里的二进制」就是「戳对应的二进制」；
   戳为空（build 没产出任何二进制）时 `package` 直接报错退出，不会打出 `1.00.00.` 这种半截版本号。

说明与证据：TESTLOG §5.62；原理归档 BUG_CASES §2.38（B38）+ INTERVIEW §4.44；细节 `Makefile` 头部注释 + `stamp` target 注释。

## 8. 仍未做
- **配置外置到 `data_root/config`**：目前 unit 仍读仓库 `config/*.json`；`ensure_data_dirs` 已建好目录但不写入。
- **崩溃归因**：`crash_handler` 只用 `backtrace_symbols_fd`，没有 `dladdr` 与 `/proc/self/maps` 快照，
  共享 `.so` 崩了也说不清是哪个模块（见 `docs/history/BUG_CASES.md` §2.30 的"止损靠闭包隔离"）。
- `comm.protocol` 只支持 `mqtt`（evt 子主题依赖 MQTT）与 `none`（离线只打印）。
  evt 三个子主题各占一条发布通道 —— `MqttComm` 的发布主题是**通道级**配置，
  不能按消息指定 topic；若将来 comm_api 支持按消息指定 topic，可收敛成一条连接。
- ~~下载无进度百分比（`percent` 恒 0/100）~~ → **已做**（2026-12-04，见 §7.9）：
  `stat(.part)` 轮询 + `ProgressFn` 回调，**没有**去解析 `curl -w` / `--progress-bar`。
  仍然没有的：中途取消接口、速率与剩余时间估算。
- `--apply` 只把清单留在日志里，不在 release 目录写 `version.json`（该文件目前由
  `install.sh layout` 写；升级侧要补"每晋升一个 release 就写一份"）。
