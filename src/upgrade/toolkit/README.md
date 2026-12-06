# toolkit/ —— OTA 发布工具集：造包 · 一键演练 · MQTT 发命令（换台机器也能跑）

这里解决三件事：

1. **造一份能真升的包**（`build_packages.sh`）：整包一份 + `media` / `comm` / `upgrade`
   每个进程各一份，带 `manifest.json` 与 Ed25519 签名。
2. **拿这份包跑一遍升级**（`run_upgrade.sh`）：在**隔离沙箱**里（默认）、
   或对着**另一台设备发 MQTT 命令**（`--mode mqtt`）、或在**真机上**（`--mode real`）。
3. **只当 MQTT 客户端用**（`mqtt_upgrade.sh`）：给个 broker 地址就发升级命令、收事件。
   不造包、不沙箱、不需要本机 `evs_upgrade` —— 升级由**设备上**的 `evs_upgrade` 执行。

只想要第 3 条（远程给设备升级）：

```bash
src/upgrade/toolkit/mqtt_upgrade.sh --broker 192.168.1.50:1883
# → 发 evs/v1/upgrade/cmd/apply，然后逐行打印设备回的
#   checking / downloading 0% / verifying / staging 100% / activating /
#   health_checking / ✅ 升级完成
# 退出码：0=done（含"已是最新"） 2=failed 3=超时没等到终态 1=用法/环境错
```

常用变体：

```bash
# 只看有没有新版本
mqtt_upgrade.sh --broker 192.168.1.50:1883 --action check

# 明确告诉设备包在哪（覆盖设备配置里的包地址；清单/签名仍按 base_url 取）
mqtt_upgrade.sh --broker 192.168.1.50:1883 --url http://10.0.0.5:8080/1.0.0/full/

# 本机顺手把包发出去（省得再开一个终端起 http）
mqtt_upgrade.sh --broker 192.168.1.50:1883 --serve payloads/dist --serve-port 8080

# 回滚到 previous
mqtt_upgrade.sh --broker 192.168.1.50:1883 --action rollback --reason "fps 掉了"
```

> **MQTT 只传命令和事件，不传包体**：tar.gz 几十 MB，协议里没这个设计 ——
> 设备按 `source.base_url`（或命令里的 `url`）用 http(s) 自己下载。
> `--serve DIR` 就是替你把 `payloads/dist` 发布出去。

造包 + 沙箱演练（想在本机完整复现一次升级时用）——
**先编一次**：`out/` 在 `.gitignore` 里，新克隆/新机器上必然没有 `out/bin/evs_*`：

```bash
# ① 先有产物（三个进程都要，layout 要从 out/bin 拷二进制 + 算库闭包）
make proc                      # 或 make / make media comm upgrade

# ② 造包 → payloads/dist/<ver>/{full,media,comm,upgrade}/
src/upgrade/toolkit/build_packages.sh

# ③ 演练：全量升级 / 单进程升级（不需要 root，不碰本机服务）
src/upgrade/toolkit/run_upgrade.sh full
src/upgrade/toolkit/run_upgrade.sh single comm

# ④ 只看状态
src/upgrade/toolkit/run_upgrade.sh status
```

> **为什么绕不开这一层**：`sandbox` / `real` 模式是**真跑一次升级** —— 验签、解包、逐文件校验、
> 晋升、切 `current`、回滚全在 `evs_upgrade` 里，脚本只负责铺隔离环境。没有二进制就是没东西可跑。
> 两个脚本**默认不碰构建**：缺产物时只报错并告诉你该敲哪条 `make`；想让脚本自己编就加 `--build`
> （日志 `payloads/build.log`）。**`--mode mqtt` 例外**：命令发给设备、由设备上的 `evs_upgrade`
> 执行，本机不需要二进制（只要有 `mosquitto_pub/sub` 和 `python3`）。

> **`<ver>` 从哪来（2026-12-04 起）**：`build_packages.sh` 取 `.version`（语义版本）+ `.build_stamp`（构建戳）拼成整包版本
> （如 `1.00.00.20261204.210618`），组件版本取 `.versions`。**构建戳由编译生成、不由打包生成** ——
> 同一份 `out/` 反复造包得到**同一个 `<ver>`（同一个目录被覆盖）**，设备侧判重因此能命中；
> 想换版本先真重编，或 `rm -f .build_stamp && make`，或 `make package VERSION=1.00.01`。
> 规则与坑：`src/upgrade/README.md` §7.11、`docs/ops/COMMANDS.md` §1.2。

## 1. 目录里都有什么

```text
toolkit/
├── mqtt_upgrade.sh       纯 MQTT 客户端：--broker 发命令 + 收事件（不造包、不沙箱）
├── build_packages.sh     造包：layout → tar → manifest.json → 签名 → 公钥自检
├── run_upgrade.sh        升级：full / single <comp> / check / rollback / status
├── tools/                ← Python 助手（结构化 JSON 都在这里做）→ README.md
│   ├── manifest.py       生成清单（files[] 逐文件 sha256 + mode，字段顺序稳定）
│   ├── requires.py       单组件清单的 requires[]（另外两个组件的 ABI 戳）
│   ├── render_config.py  渲染沙箱配置（改 install_root/base_url/systemctl）
│   └── README.md         三个脚本的入参 / 输出 / 硬约束（改版本号正则前必读）
├── crash/               运行时崩溃报告目录（空目录 = 没崩过，不是源码）
├── payloads/             ← 生成物（git 忽略），见 §2
└── README.md
```

## 2. `payloads/` 的生成结构（**按进程分开**）

```text
payloads/
├── dist/<ver>/full/       evs-app-<ver>-<hw>.tar.gz + manifest.json + manifest.sig
├── dist/<ver>/media/      同上，包内只有 media 一棵子树
├── dist/<ver>/comm/       同上，只有 comm
├── dist/<ver>/upgrade/    同上，只有 upgrade（换掉的是升级程序自己，下次启动生效）
├── stage/<ver>/root/      build_packages.sh 铺的临时 install_root（layout 产物）
├── sandbox/               run_upgrade.sh 的隔离演练目录（root/ data/ 日志）
└── keys/                  演示密钥（ota_ed25519.pem/.pub，私钥不入库）
```

**每个 target 一个目录**是硬性的：设备侧包名固定 `evs-app-<version>-<hw>.tar.gz`
（`DoDownload` 的默认规则），四个包放同一目录会互相覆盖；不同目录 = 不同 `base_url`。

包内结构必须等于部署布局（`ExtractPackage` → `PromoteStaged` 直接 rename 成
`releases/<ver>`，多一层少一层都不行）：

```text
full 包                             单组件包（以 comm 为例）
  media/bin/evs_media                 bin/evs_comm
  media/lib/*.so                      lib/*.so
  media/version.json                  version.json
  media/abi.json                      abi.json
  comm/...  upgrade/...
```

| 包 | 内容 | 装到哪 |
| --- | --- | --- |
| `full` | 三个进程的 `bin` + 各自自研 `.so` 闭包 + `version.json` + `abi.json` | 整个 `releases/<ver>/` |
| `media` | 只有 `evs_media` 那一棵 | `releases/<ver>/media/`，其余组件从上一版**硬链接**补齐 |
| `comm` | 只有 `evs_comm` 那一棵 | `releases/<ver>/comm/` |
| `upgrade` | 只有 `evs_upgrade` 那一棵 | `releases/<ver>/upgrade/` |

第三方库（ffmpeg / mpp / mqtt 等）**不进包**：它们属于平台基线，在
`install/<hw>/lib`。进包的只有 `out/lib` 里的自研 `.so`（`install.sh layout` 算的闭包）。

## 3. 沙箱演练到底验了什么

`--mode sandbox`（默认）造一个完全隔离的 `install_root` / `data_root`：

| 项 | 沙箱里的值 | 为什么 |
| --- | --- | --- |
| `install_root` | `payloads/sandbox/root` | 绝不动 `/opt/edgevision` |
| `data_root` | `payloads/sandbox/data` | 状态/下载/日志都留下，好查 |
| `source.base_url` | `file://…/dist/<ver>/<target>/` | 不联网、不起服务 |
| `services.systemctl_bin` | `/bin/true` | 没有真 systemd，停起是空操作 |
| `comm.protocol` | `none` | 没有 broker，别刷连接失败 |
| `health.rtsp_url` | `--rtsp`，默认 `rtsp://127.0.0.1:8550/live/ch0` | 见下 |

**真的在跑的部分**：验签 → 版本/hw/abi 判定 → 下载 → `payload_bytes` sha 比对 →
解包 → 逐文件 sha + 权限校验 + 白名单 → 晋升（组件包还会硬链接补齐邻居）→
ABI/依赖闭包门禁 → 停服/切链/起服（桩）→ 健康检查 → 回滚。

**沙箱里必然失败的一步**：健康检查要 `ffprobe` 抓到 ≥ `min_fps` 的帧，沙箱没有真视频流，
所以终态是「`E_HEALTH` → 自动回滚」。这**不是跑挂了**：脚本把它当"按预期拦截"，
返回 0 并提示。要看 `COMMITTED`，只能在真机上：

```bash
src/upgrade/toolkit/run_upgrade.sh full --mode real --sudo --rtsp rtsp://127.0.0.1:8550/live/ch0
```

## 4. 沙箱的「出厂版本」= 回滚点

第一次跑会先用 `install.sh layout --version 0.9.0` 铺一份基线（`--baseline` 可改）。
基线和新包**同源**，所以 `abi.json` 的戳一模一样 —— 这样单组件升级里的
`requires[]` 门禁是**真在比对**，而不是靠"缺 abi.json 就跳过"混过去。

`--baseline` 不能等于包版本（那样 `check` 会判"已是最新"，就没有升级可演）。

## 5. 清单里几个容易踩的字段

- `target.min_from` **必填**且必须是 `X.Y.Z`（`ParseManifest` 会拒空串），脚本默认写 `0.0.0`。
- `size_bytes` / `payload_sha256` 指的是**下载到的 tar.gz**，不是解包后的目录。
- `files[]` 是**白名单**：包里多一个没声明的文件就是 `E_SCHEMA`。脚本逐文件遍历生成，
  所以别手工往 tar 里塞东西。
- `kind=component` 的清单必须带 `component`，推荐带 `abi_stamp` 与 `requires`
  （`tools/requires.py` 从 release 里另外两个组件的 `abi.json` 取戳）。
- 签名是对 `manifest.json` 的**原始字节**（`openssl pkeyutl -sign -rawin`），不是对摘要再哈希。

## 6. 已知限制（别当成 bug）

- 包大：整包 ~19MB（三个 `bin` + 10 个自研 `.so`），组件包 3.5–8.4MB。
- **前置是"先编一次"**：`out/` 在 `.gitignore` 里，新克隆/新机器上没有任何 `out/bin/evs_*`。
  `build_packages.sh` 需要三个二进制（layout 拷二进制 + 算库闭包），
  `run_upgrade.sh` 的 `sandbox`/`real` 需要 `evs_upgrade`（升级动作都在它里面）。
  两个脚本**默认只报错 + 给出该敲的 `make`**，加 `--build` 才自动补编（日志 `payloads/build.log`，
  且只编 target、不改 `EVS_PROCESS`，不会把你 `make proc PROC=media` 的设置改回去）。
  `--mode mqtt` 不需要本机二进制（命令发给设备执行）。
- `--mode mqtt` 需要设备侧改一次 `source.base_url`（配置热改不生效，要重启 `evs-upgrade`）。
- `--mode real` 会真停服/起服，务必确认 `current`/`previous` 都在（`install.sh layout` 会预置）。
- 演示密钥只保证"本机造包 → 本机验签"；产线请 `--key` 换离线私钥，公钥装到
  `/etc/evs/ota_ed25519.pub`（`install.sh` 有意不装公钥：公钥必须放在可升级目录之外）。
- 板端 `mosquitto_pub/sub` 在 `install/<平台>/bin`，动态库在 `../lib` 且不在系统 ld 缓存里：
  脚本会自动补 `LD_LIBRARY_PATH`；手工敲命令时要自己加，否则报
  `libmosquitto.so.1: cannot open shared object file`（本轮实测）。
- 跨架构（x86 发布 → aarch64 板端）未实测，见 `src/upgrade/README.md` §7.6。

原理与设计见 `src/upgrade/README.md` §7.8 与 `docs/design/DESIGN_UPGRADE.md`；
四条远程命令的收尾语义见 `src/upgrade/README.md` §7.7。
