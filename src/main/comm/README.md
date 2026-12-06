# src/main/comm —— 通信进程（`evs_comm`，进程 2）

> 定位：把 `config/comm.json` 的 `channels[]` 变成**真在跑**的 UDP / MQTT 通道，
> 统一打印收到的报文与状态变化，并在启动失败/断线时自己重试。
> 通道库（`CommBase` / `UdpComm` / `MqttComm` / `CommManager`）在 [../../comm/README.md](../../comm/README.md)。

## 1. 构成

| 文件 | 行数 | 内容 |
| --- | --- | --- |
| `main_comm.cpp` | 446 | 全部实现：配置读取 → 建通道 → 统一回调 → 退避重试 → 信号退出 |

单文件、无额外类：这是**骨架阶段的定位**（见 §4）。所以它只链 `common_api` + `comm_api`，
不碰 `pipeline` / `platform`（`run_t8_deps.sh` 会断言它没有对 MPP/FreeType 的 `DT_NEEDED`）。

## 2. 做的事（按 `main` 的顺序）

1. 装崩溃 handler（早于任何线程）；
2. 读配置：`config/comm.json` → `../config/comm.json`（显式传路径则只试该路径）；
   把 `channels[]` 解析成 `evs::comm::CommConfig`；
3. `CommManager::getInstance().Create(cfg)` + `Start()`，逐通道建起来；
4. 注册**统一收包回调**：打印 通道名 / topic / peer / 长度 / 前若干字节（不做业务解析）；
5. 主循环：每秒检查一次通道状态，失败或断线按 `reconnect_delay_ms` **指数退避**重试；
6. `SIGINT` / `SIGTERM` → `StopAll()` + `Clear()` → 退出 0。

## 3. 为什么"重试"在进程里而不是库里

`CommBase::Start()` 的契约是「`DoStart` 失败 → `state=kError` 并返回 false，**接收线程不启动**」；
而 `MqttComm` 的断线重连写在 `ReceiveLoop()` 里 —— 线程没起来就永远跑不到那段。所以
"broker 比 `evs_comm` 晚起""broker 被重启后 comm 先被拉起"这类时序**只能由调用方重试**。
库的契约保持不变（T6 断言不受影响），实测 `mosquitto_connect()` 上次失败后可以再次调用。

另外：**没有配置文件 / 通道建不起来时不退出**，只打印原因并等信号 ——
否则 systemd 里它会因 broker 没起来而反复重启（变成 start-limit 死循环）。

## 4. 还没做的事（有意留白）

明记录在 [../../comm/README.md](../../comm/README.md) §9：

- 拉起并守护 broker（fork/exec）；
- 消息分帧与编解码、**命令路由**（业务分发在 `evs_media` 的 `MediaCommandBridge` 里，不在本进程）；
- 心跳超时判定、状态汇聚、TLS。

也就是说：本进程现在是**"通道存活 + 报文可见"的观测壳**，不是业务中枢。

## 5. 配置

```json
{ "channels": [
  { "name": "udp0", "type": "udp",  "role": "server", "local_port": 9000 },
  { "name": "mqtt0","type": "mqtt", "role": "server",
    "host": "127.0.0.1", "port": 1883, "topic": "evs/v1/#", "client_id": "evs_comm" }
] }
```

字段语义真源 = `src/comm/comm_types.h::CommConfig`；`role` 对 MQTT 只影响默认 topic
（broker 是独立进程，见 `comm/README.md` §3）。

## 6. 已知限制

1. 收到的报文**只打印不处理**：真正的命令处理在 `evs_media`（媒体）与 `evs_upgrade`（升级）里。
2. `evs_media` **不读** `comm.json`（它的命令通道走环境变量），两份配置互不影响。
3. 没有消息持久化 / 离线缓存；broker 不在时发出的消息直接失败。
4. 单进程内的通道数没有上限校验，配很多通道会占用同样多的连接与线程。
