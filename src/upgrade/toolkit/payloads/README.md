# payloads/ —— 升级包与所有生成物（**内容不进 git**）

这个目录里除了本文件全是生成物：

| 子目录 | 谁生成 | 里面是什么 |
| --- | --- | --- |
| `dist/<ver>/full/` | `build_packages.sh` | 整包：`evs-app-<ver>-<hw>.tar.gz` + `manifest.json` + `manifest.sig` |
| `dist/<ver>/media/` | 同上 | 只有 `evs_media` 那一棵子树的组件包 |
| `dist/<ver>/comm/` | 同上 | 只有 `evs_comm` |
| `dist/<ver>/upgrade/` | 同上 | 只有 `evs_upgrade` |
| `stage/<ver>/root/` | `build_packages.sh`（内部调 `install.sh layout`） | 临时 `install_root`：`releases/<ver>/{media,comm,upgrade}/{bin,lib,*json}` |
| `sandbox/` | `run_upgrade.sh` | 隔离演练目录：`root/`（install_root）+ `data/`（状态/下载/日志）+ `upgrade.json` |
| `keys/` | `build_packages.sh` | 演示 Ed25519 密钥对（`ota_ed25519.pem` 私钥 **绝不入库**） |

## 为什么"四个包不能放一个目录"

设备侧包名是写死的：`evs-app-<version>-<hw>.tar.gz`（`upgrade_service.cpp::DoDownload`，
除非命令里带 `url` 覆盖）。所以 `full` 和三个组件包必须各占一个目录，
各自作为一个 `source.base_url`，否则会互相覆盖 / 404。

## 包内结构（= 部署布局，按进程分）

```text
full 包                             单组件包（以 comm 为例）
  media/bin/evs_media                 bin/evs_comm
  media/lib/libcapture.so …           lib/libcomm_api.so …（本进程的自研库闭包）
  media/version.json                  version.json
  media/abi.json                      abi.json
  comm/…
  upgrade/…
```

- 只装 `out/lib` 里的**自研** `.so`；第三方库（ffmpeg/mpp/mqtt…）属于平台基线，
  在 `install/<hw>/lib`，不进包（进包会让每个组件目录都翻倍）。
- `version.json` / `abi.json` 由 `install.sh layout` 的同一段代码写，包里的和部署上的**同一个戳**。

清空重来：

```bash
rm -rf src/upgrade/toolkit/payloads/{dist,stage,sandbox,keys}
```
