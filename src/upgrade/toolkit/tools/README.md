# src/upgrade/toolkit/tools —— 打包 / 演练脚本的 Python 助手（3 个文件）

> 定位：`build_packages.sh` / `run_upgrade.sh` 里"**用 bash 写容易错、错了又很难发现**"的那几段，
> 拆成独立 Python 脚本。分工是硬的：**bash 只管流程与外部命令，Python 只管结构化数据（JSON）**。
> 打包与演练的完整用法见 [../README.md](../README.md)；升级库的语义见 [../../README.md](../../README.md) §7。

## 1. 为什么是 Python 而不是 bash

| 任务 | 用 bash 的后果 |
| --- | --- |
| 包内**每个文件**算 sha256 + 记录 mode，再按固定顺序写 JSON（`manifest.py`） | 得靠 `find` + `stat` + 手拼字符串，字段顺序不稳就每次 diff 都变，review 时看不出实质改动 |
| 改沙箱配置里的几个键（`render_config.py`） | `sed` 改 JSON 最典型的错法是"**语法还能过、语义变了**"（多一个逗号 / `8550` 变 `855` / `target.abi` 被吃掉），要等到设备侧 `CheckManifest` 报 `E_SCHEMA` 才发现，中间已经浪费一次升级机会 |
| 跨组件读 `abi.json` 拼 `requires[]`（`requires.py`） | 手写循环 + 字符串拼接，缺一个邻居就生成一个空戳，而空戳会被 `ParseManifest` 直接拒 |

**零第三方依赖**：只用标准库 `hashlib` / `json` / `os` / `re` / `sys` —— 打包机不需要 `pip install` 任何东西。

## 2. 三个脚本

| 脚本 | 行数 | 谁调用 | 入参 | 输出 |
| --- | --- | --- | --- | --- |
| `manifest.py` | 119 | `build_packages.sh:342` | **环境变量** `SRC_DIR PKG_PATH OUT_PATH KIND COMP VER M_HW M_ABI M_MIN_FROM M_COMMIT M_BUILT_AT`，可选 `STAMP REQS PROTO_VER COMP_VER COMPONENTS_VER` | 写 `OUT_PATH`（`manifest.json`） |
| `requires.py` | 42 | `build_packages.sh:363`（`$(…)` 捕获 stdout） | **位置参数** `<release_root> <本组件> <组件...>` | stdout 一行 JSON 数组 |
| `render_config.py` | 65 | `run_upgrade.sh:223` | **环境变量** `CFG_SRC CFG_OUT SB_ROOT SB_DATA BASE_URL PUBKEY RTSP SYSTEMCTL_BIN`，可选 `FFPROBE PROTOCOL` | 写 `CFG_OUT`（沙箱配置） |

### `manifest.py` 的硬约束（设备侧 `VerifyStagedFiles` / `ParseManifest` 会拒）

1. **`files[]` 是白名单**：包里多一个没声明的文件就是 `E_SCHEMA` —— 所以它逐文件遍历生成，
   别手工往 tar 里塞东西；
2. 不许出现**符号链接 / 设备 / 管道**（在打包机上就该拦住，而不是等设备解包后才失败）；
3. `path` 必须是相对路径、不含 `..`；
4. `payload_sha256` / `size_bytes` 指的是**下载到的 tar.gz**，不是解包后的目录。

### `requires.py` 的语义

```json
"requires": [{"component": "media", "abi_stamp": "9f2c…64 位十六进制…"}]
```

意思不是"media 必须是我编译时那一版"，而是"**media 的 ABI 必须和这个戳一致**"：
media 只重编（没动导出符号 / 契约头）时戳不变，升级照样通过；改了一个导出符号就拒。
两条实现细节：**不写自己**（自己的戳走 `abi_stamp` 字段）；邻居缺 `abi.json` 时**跳过该条**
（写空戳会让 `ParseManifest` 直接拒）。

### `render_config.py` 改哪三项、为什么

| 键 | 沙箱里的值 | 为什么 |
| --- | --- | --- |
| `install_root` / `data_root` | `payloads/sandbox/{root,data}` | 绝不动 `/opt` 与 `/data` |
| `source.base_url` | `file://…/payloads/dist/<ver>/<target>/` | 本机演练不联网、不起服务 |
| `services.systemctl_bin` | `/bin/true` | 沙箱没有真 systemd，停起是空操作 |

其余键**全部继承** `config/upgrade.json`（不做白名单重写，避免新配置项被脚本悄悄吃掉）。

## 3. 版本号必须三处一致（改了要一起改）

`manifest.py` 里的 `COMP_VER_RE = ^\d{1,9}(\.\d{1,9}){2,4}$` 与 **C++ 侧 `SplitVersion`**、
**`install.sh` 的 `VER_RE`** 逐字对齐。三处不一致就会出现「**打包过、设备拒收**」这种最难查的错配。
另外两条口径：

- 组件版本 **3~5 段纯数字、不带构建戳**（代码没变就不该动版本，否则判重没意义）；
- 单组件包写 `manifest.component_version`（设备按它判重 → 不下载、不切链）；
  整包写 `manifest.components{media,comm,upgrade}`（云端一看清单就知道这一套里各自几版）。

## 4. 手工单跑时的注意

1. `manifest.py` / `render_config.py` 的**入参只有环境变量**：直接 `python3 tools/manifest.py`
   会 `KeyError`。要先照 bash 里的方式导出变量，或看脚本头注释的变量清单。
2. `requires.py` 是位置参数，输出到 stdout，典型用法是让 bash 捕获：
   `reqs="$(python3 tools/requires.py "$RELEASE_ROOT" "$target" $COMPONENTS)"`。

## 5. 已知限制

1. 需要系统里有 `python3`（打包机 / 开发机默认都有；板端不需要它，脚本不在设备上跑）。
2. `__pycache__/` 是 Python 自动生成的字节码缓存（**不要提交**）；本轮补文档时它已在工作区。
3. 本目录**不做签名**：签名（`openssl pkeyutl -sign -rawin`，对 `manifest.json` 原始字节）
   在 `build_packages.sh` 里完成；Python 这边只保证 JSON 结构与字段顺序。
4. 三个脚本没有单元测试（校验实际由设备侧 C++ 的 `upgrade` 库与 `run_t7_upgrade.sh` 反向验证）。
