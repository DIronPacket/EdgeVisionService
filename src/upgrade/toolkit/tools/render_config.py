#!/usr/bin/env python3
"""渲染沙箱配置文件（run_upgrade.sh 调用，参数走环境变量）。

为什么不在 run_upgrade.sh 里用 sed 改 JSON：JSON 改坏的样子往往是"语法还能过、
语义变了"（多一个逗号、把 8550 改成 855、target.abi 被吃掉），而这种错要等到
CheckManifest 报 E_SCHEMA 才发现，中间已经浪费一次升级机会。用 json 模块改，
改完再 dump，至少保证结构是对的。

必须改的三项（其余从 config/upgrade.json 继承）：
  install_root / data_root  → 沙箱内，绝不动 /opt 与 /data
  source.base_url           → file://<payloads/dist>/<ver>/<target>/（本机不联网）
  services.systemctl_bin    → /bin/true（沙箱里没有真 systemd，停起都是空操作）

环境变量：CFG_SRC CFG_OUT SB_ROOT SB_DATA BASE_URL PUBKEY RTSP
          SYSTEMCTL_BIN [FFPROBE] [PROTOCOL]
"""
import json
import os
import sys

ENV = os.environ


def main():
    with open(ENV["CFG_SRC"]) as fh:
        cfg = json.load(fh)

    cfg["install_root"] = ENV["SB_ROOT"]
    cfg["data_root"] = ENV["SB_DATA"]

    cfg.setdefault("source", {})
    cfg["source"]["base_url"] = ENV["BASE_URL"]
    cfg["source"]["type"] = "http"          # fetcher 只看 URL 前缀，file:// 直接认

    cfg.setdefault("verify", {})
    cfg["verify"]["public_key"] = ENV["PUBKEY"]

    cfg.setdefault("health", {})
    cfg["health"]["rtsp_url"] = ENV["RTSP"]
    if ENV.get("FFPROBE"):
        cfg["health"]["ffprobe_path"] = ENV["FFPROBE"]

    cfg.setdefault("services", {})
    cfg["services"]["systemctl_bin"] = ENV["SYSTEMCTL_BIN"]
    # 沙箱里不重启自己：真 systemd 下 restart_self 会用 systemctl 重启 evs_upgrade，
    # 在 /bin/true 桩上虽然是无害空操作，但会让日志出现一条误导性的"将重启自己"。
    cfg["services"]["restart_self"] = False

    cfg.setdefault("comm", {})
    if ENV.get("PROTOCOL"):
        # none = 不建通道（沙箱里没有 broker，建通道只会刷一堆连接失败日志）
        cfg["comm"]["protocol"] = ENV["PROTOCOL"]

    with open(ENV["CFG_OUT"], "w") as fh:
        json.dump(cfg, fh, indent=2, ensure_ascii=False)
        fh.write("\n")
    print("[run] 沙箱配置 = %s" % ENV["CFG_OUT"])
    print("[run]   install_root = %s" % cfg["install_root"])
    print("[run]   data_root    = %s" % cfg["data_root"])
    print("[run]   base_url     = %s" % cfg["source"]["base_url"])
    print("[run]   health.rtsp  = %s" % cfg["health"]["rtsp_url"])


if __name__ == "__main__":
    main()
