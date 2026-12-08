# 三进程拆分设计（媒体 / 通信 / 升级）+ 进程间通信对象

> **状态：部分落地（2026-11-14）**。
> 1. **共享通信库已落地**：`src/comm/` → `libcomm_api.so`（`CommBase` 抽象基类 + `UdpComm`/`MqttComm` + 全局单例 `CommManager`）。位置与本文原计划的 `src/common/comm/` 不同，接口以代码为准（[../../src/comm/README.md](../../src/comm/README.md)）。
> 2. **媒体 / 通信两个进程入口已拆**：`src/main/media/` → `evs_media`、`src/main/comm/` → `evs_comm`。**不按本文 §2 放在 `src/media/`、`src/comm/`**：`src/comm` 已被通信库占用，且约定进程代码集中在 `src/main/`。两者可分别编译（`-DEVS_PROCESS=media|comm|media,comm`、`make media` / `make comm`，不指定 = 都编）。
> 3. **升级进程已落地（2026-11-15 骨架 → 2026-12-04 运行时 M0–M3）**：`src/upgrade/` → `libupgrade_api.so` + `src/main/upgrade/` → `evs_upgrade`（`-DEVS_PROCESS=upgrade`、`make upgrade` / `make run-upgrade`）；清单/验签/取数/槽位/状态机已实现，**解包/逐文件校验/晋升/清理/多服务停起/ffprobe 帧率/单组件升级（`abi_stamp` 门禁 + `E_DEPS` 闭包）也已补齐**，源码内无 `E_NOTIMPL` 桩（独立设计见 [DESIGN_UPGRADE.md](DESIGN_UPGRADE.md)，验收见 [TESTLOG §5.25](../history/TESTLOG.md) / §5.52 / §5.60）。
> 4. **仍未做**：`evs_comm` 拉起并守护 broker、消息编解码 / 命令路由 / 心跳超时判定、媒体进程真正收发 `media/report/*` 与 `media/cmd`、跨进程联调。
> 最后更新：2026-12-04；适用分支：`rk3588`；代码校准点：`422b2c4`（+ 工作树：通信层 + 进程拆分 + 升级运行时 M0–M3）。
> 相关文档：[ARCHITECTURE.md](../ARCHITECTURE.md)（当前单进程架构）· [ROADMAP.md](ROADMAP.md)（功能路线与 OTA）· [STATUS.md](../STATUS.md)（完成度与问题）· [TESTLOG.md](../history/TESTLOG.md)（验证记录）· [HANDOFF.md](../HANDOFF.md)（接手规范）

## 1. 背景与目标

当前仓库是**单进程**结构：`src/main/test/main_node.cpp`（`testnode`）装配整条链路，采集 → 预处理 → 编码 → 推流全部在同一个进程里。

演进方向是拆成 **3 个独立进程 + 1 个共享通信库**：

| 需求 | 含义 |
| --- | --- |
| 媒体处理独立成进程 | 采集/编码/推流；出问题时不能连带升级与通信一起挂 |
| 通信对象所有进程共用 | 一份 MQTT 客户端封装代码（`libcomm_api.so`），三进程各自实例化互不干扰 |
| 三个进程各自一个目录 | `src/media/` · `src/comm/` · `src/upgrade/` |
| 进程间只通过消息总线 | 不共享内存、不共享对象；共享的是**同一份库代码 + 同一套 topic 协议** |

设计原则：

1. **一个进程只做一件事**，崩溃域隔离（媒体崩了不影响升级与通信）。
2. **通信层是库，不是单例**：`MqttClient` 每个进程各持一个实例，禁止跨进程"共享对象"。
3. **topic 即接口**：进程间契约写在 `mqtt_topics.h` + 消息 schema 里，不靠头文件耦合。
4. **可回退**：拆分期间保留 `EdgeVisionService` 与 `testnode`，旧链路始终可跑。

## 2. 目标目录结构

```text
src/
├── CMakeLists.txt              # 只登记子目录
├── common/                     # 既有公共基础库 → libcommon_api.so（与硬件无关）+ libframe_pool_api.so（帧内存池，唯一带 MPP；2026-11-30 拆出）
│   ├── MemManager/  configmgr/  preprocess/  profiler/  frame_mem.*  json.hpp
│   └── comm/                   # ★新增：通信对象（独立库 libcomm_api.so，三进程共用同一份代码）
│       ├── comm_events.h       # 事件/命令枚举（三进程共享语义）
│       ├── mqtt_topics.h       # 统一 topic 命名空间常量
│       ├── mqtt_message.h/.cpp # 消息体：topic + payload + qos + 时间戳
│       ├── mqtt_codec.h/.cpp   # payload 编解码（复用 common/json.hpp）
│       ├── mqtt_client.h/.cpp  # ★通信类本体：封装 libmosquitto，pimpl 隐藏 C 类型
│       └── CMakeLists.txt      # add_library(comm_api ${MODULE_LIB_TYPE} ...)
├── platform/                   # 平台后端 → platform_api（不动）
├── pipeline/                   # 媒体处理流水线节点 → pipeline_api（节点目录 module_*，与源文件同名）
│
├── media/                      # ★进程 1：媒体处理服务
│   ├── main.cpp                # 由 src/main/test/main_node.cpp 迁入
│   ├── media_service.h/.cpp    # 进程编排：读 node.json → PipelineBuilder → 启停 + SIGINT
│   └── CMakeLists.txt          # add_executable(evs_media ...)
├── comm/                       # ★进程 2：通信服务（目录已存在且为空，直接落地）
│   ├── main.cpp
│   ├── comm_service.h/.cpp     # broker 生命周期 + 命令路由 + 状态汇聚 + 健康检查
│   └── CMakeLists.txt          # add_executable(evs_comm ...)
├── upgrade/                    # ★进程 3：升级服务
│   ├── main.cpp
│   ├── upgrade_service.h/.cpp  # 版本查询 / 下载 / 校验 / 切换（先骨架）
│   └── CMakeLists.txt          # add_executable(evs_upgrade ...)
├── algorithm/                  # 既有空目录（预留算法域，本次不动）
└── main/                       # 保留：EdgeVisionService 兼容壳（空壳 main.cpp 不动）
```

产物：`out/bin/{evs_media, evs_comm, evs_upgrade}`（+ 验收程序 `test_comm` / `test_upgrade`）；库 `out/lib/{libcommon_api.so, libframe_pool_api.so, libcomm_api.so, libupgrade_api.so, libpipeline_api.so, libcapture.so, libdecoder.so, libencoder.so, librtsp.so}`（`platform_api` 是 `INTERFACE` 聚合层，不产生二进制）。

> **实际落地（2026-11-14）与上图的不同处**（以上图为准的地方就不用看这段）：
> - 通信库：`src/common/comm/` → 实际 **`src/comm/`**（顶层独立库 `comm_api`）；内部也不是单一 `MqttClient`，而是 `CommBase` 抽象基类 + `UdpComm`/`MqttComm` 两后端 + 全局 `CommManager`。
> - 媒体进程：`src/media/` → 实际 **`src/main/media/`**（`main_media.cpp` 入口 + `media_service.{h,cpp}` 编排）；兼容壳 `src/main/main.cpp` 在原位复用同一份 `media_service`。
> - 通信进程：`src/comm/` → 实际 **`src/main/comm/`**（`main_comm.cpp`）—— `src/comm/` 这个名字已被库占用，不能再放进程。
> - 升级进程：`src/upgrade/` → 实际 **`src/upgrade/`（库 `upgrade_api`）+ `src/main/upgrade/`（进程 `evs_upgrade`）** —— 与 media/comm 同样是「库 + `src/main/` 下进程入口」两段式（2026-11-15）。
> - `src/CMakeLists.txt`：新增了 `add_subdirectory(upgrade)`（库）；进程子目录挂在 `src/main/CMakeLists.txt` 下，用 `EVS_PROCESS`（`all|media|comm|upgrade`，可逗号组合）+ `EXCLUDE_FROM_ALL` 控制默认编译集。

`src/CMakeLists.txt` 目标形态：

```cmake
add_subdirectory(common)      # 内部再 add_subdirectory(comm) → comm_api
add_subdirectory(pipeline)
add_subdirectory(platform)
add_subdirectory(media)
add_subdirectory(comm)
add_subdirectory(upgrade)
add_subdirectory(main)        # 兼容壳，最后
```

## 3. 分层决策：`platform/` 与 `pipeline/` **不进** `media/`

**结论：不搬。** 三个理由，按硬度排序。

### 3.1 三种"变更原因"不能焊死在一条路径上

| 目录 | 本质 | 因为什么而改动 |
| --- | --- | --- |
| `platform/` | 硬件后端适配层（V4L2 / FFmpeg / MPP / ZLM） | 换平台、换芯片、换 SDK |
| `pipeline/` | 业务节点库（vi / vpss / push / print） | 加节点、改节点语义 |
| `media/` | 进程生命周期（配置装载、启停、信号、IPC 接入） | 进程编排需求 |

三者变化频率与责任人不同；塞进同一目录等于把三个变化轴耦合到一条路径上，未来第一件事就是抽出来。

### 3.2 会出现反向依赖（最硬的理由）

`src/comm`（通信服务）将来要枚举设备能力（分辨率、编码格式）上报；`src/upgrade`（升级服务）将来要暂停/恢复推流。若 `platform`/`pipeline` 藏在 `media/` 下：

```text
src/comm/    ──依赖──▶ src/media/platform/
src/upgrade/ ──依赖──▶ src/media/pipeline/
```

通信/升级进程反向依赖"媒体进程的私有目录"，目录结构立刻成环。`src/algorithm/` 这个既有空目录也说明作者预期过独立算法域——它同样需要 `encoder`/`decoder`。

### 3.3 CMake 传播链要重走一遍，P1-2 的坑会再踩

当前 ZLM/FFmpeg 头路径全局唯一的来源是这条链：

```text
rtsp ──(BUILD_RTSP_MODULE=ON)──▶ platform_api(INTERFACE) ──PUBLIC──▶ pipeline_api ──▶ 可执行文件
```

`src/platform/CMakeLists.txt:18` 的注释已写明：这条链断一次，`module_push`/`module_vi` 立即编译失败（历史坑见 `docs/history/TESTLOG.md` §5.18）。搬家要改 `src/CMakeLists.txt`、`pipeline/CMakeLists.txt` 里 `${PROJECT_SOURCE_DIR}/src/pipeline`、4 个 `module_*` 的相对路径，改完必须换新构建目录全量验证 —— 成本真实、收益为零。

### 3.4 判断规则（以后加目录直接套）

> **可复用的 = 顶层库目录；只服务一个进程且不可复用的 = 进程目录里。**

按此规则：`platform`/`pipeline` 是"库 → 顶层"，`media/main.cpp` + `media_service` 是"进程入口 → 放 `media/`"。

### 3.5 备选方案（若将来确实要重构）

| 方案 | 优点 | 缺点 | 结论 |
| --- | --- | --- | --- |
| A. `platform`+`pipeline` 搬进 `src/media/` | 物理上"媒体相关一眼看到" | 反向依赖、三轴耦合、必拆、传播链重走 | ❌ 不采用 |
| B. 现状 + `src/media/` 只放进程入口 | 复用边界清晰、CMake 零改动、增量最小 | 目录上看不出"媒体域" | ✅ **采用** |
| C. `src/libs/{common,platform,pipeline}` + `src/apps/{media,comm,upgrade}` | 业界标准的 libs/apps 分离 | 一次性大改，全部传播链重走 + 全量验证 | 🟡 三进程跑通后再单独立项 |

方案 B 下若想"看得见媒体域"，用两件事表达，不动文件位置：

```cmake
# src/media/CMakeLists.txt —— 媒体域聚合视图（纯声明，零成本）
add_library(media_domain INTERFACE)
target_link_libraries(media_domain INTERFACE pipeline_api platform_api)
```

```text
┌ 媒体域 ─────────────────────────┐   ┌ 通信域 ┐     ┌ 升级域 ┐
│ src/media      (进程入口)        │   │src/comm│     │src/upgrade│
│   ├ src/pipeline  (节点库)       │   │        │     │           │
│   └ src/platform  (后端库)       │   │        │     │           │
└─────────────────────────────────┘   └────────┘     └───────────┘
        共同依赖：src/common（含 comm/ 通信对象）
```

## 4. 三个进程的职责边界

| 进程 | 目录（计划 → 实际） | 产物 | 配置 | 主要依赖 | 职责 |
| --- | --- | --- | --- | --- | --- |
| 媒体处理 | `src/media/` → **`src/main/media/`** | `evs_media`（+ 兼容壳 `EdgeVisionService`） | `config/node.json` | common + comm + pipeline + platform | 采集/编码/推流；收 `media/cmd`（**2026-12-03 已接**：`media_command_bridge` → **按 `node` 分流到 `OsdNode`/`VpssNode`/`RecordNode` 的 `hot_*`**（2026-12-09）→ 回执 `/rpy`，`seq=0` 不回执）；发 `media/report/*`（**仍未接**，除 `detect`） |
| 通信服务 | `src/comm/` → **`src/main/comm/`**（`src/comm/` 是库 `comm_api`） | `evs_comm` | `config/comm.json` | common + comm | 命令路由、状态汇聚、心跳超时判定；broker 拉起/守护**尚未实现** |
| 升级服务 | `src/upgrade/`（库）→ **`src/upgrade/` + `src/main/upgrade/`（骨架 2026-11-15 → 运行时 M0–M3 2026-12-04）** | `evs_upgrade` | `config/upgrade.json` | common + comm + upgrade | 收 `upgrade/cmd/*`、上报 `upgrade/evt/*`、版本/包校验与切换（解包/逐文件校验/原子晋升/多服务停起/健康检查/单组件升级**均已实现**） |

### 4.1 关于 broker 位置（重要事实）

`libmosquitto` **只有客户端**，broker 是独立可执行（本仓库已装到 `install/rk3588/sbin/mosquitto`）。因此 `evs_comm` 有两种形态：

- **A**：`evs_comm` 用 `fork`+`exec` 拉起 `sbin/mosquitto -c config/mosquitto.conf`，`waitpid` 守护并崩溃重启 —— "通信服务"确实自己管着 broker。
- **B（★ 2026-11-30 已采用）**：broker 由 systemd / 容器入口单独拉起，`evs_comm` 只做路由与状态汇聚。**当前实现**：`scripts/deploy/evs-broker.service`（`Before=evs-media/comm/upgrade`）+ `evs.target` 的 `Wants=`（同一事务才保证顺序）+ `evs-comm.service` 的 `After=/Wants=`（软依赖，不连坐）+ 开发态 `make run-broker` / `run-all` 第一步；配置 `config/mosquitto.conf`。
  客户端侧的兜底：启动期失败按指数退避重试（`main_comm.cpp`），运行期断开按指数退避 `mosquitto_reconnect`（`mqtt_comm.cpp:270-305`）。
- 方案 A 未实现，也不再计划（代码量大、要自己处理僵尸/日志/降权；见 BUG_CASES §2.19 的取舍说明）。


## 5. 通信对象（`libcomm_api.so`）接口草案

C++14 约束（不用 `std::any`/`if constexpr`/结构化绑定）；`pimpl` 隐藏 `<mosquitto.h>`，对外头文件不暴露第三方类型（HANDOFF §2.7）。

```cpp
// src/common/comm/mqtt_client.h
namespace evs { namespace comm {

struct ClientOptions {
    std::string host            = "127.0.0.1";
    int         port            = 1883;
    std::string unix_socket;                  // 非空则走 UDS，本机进程间开销更低
    std::string client_id;                    // 建议 evs-<proc>-<pid>
    std::string username, password;
    bool        clean_session   = true;
    int         keepalive       = 30;
    int         reconnect_delay = 1;           // 秒
};

enum class ConnState { Disconnected, Connecting, Connected, Reconnecting };

using MessageHandler = std::function<void(const std::string& topic,
                                          const std::string& payload)>;
using StateHandler   = std::function<void(ConnState)>;

class MqttClient {
public:
    explicit MqttClient(const ClientOptions& opt);
    ~MqttClient();
    MqttClient(const MqttClient&)            = delete;   // 不可拷贝：持有 C 句柄与线程
    MqttClient& operator=(const MqttClient&) = delete;

    bool Start();                                       // lib_init → new → connect → 起 loop 线程
    void Stop();                                        // ★ disconnect → loop_stop → destroy → lib_cleanup
    bool Publish(const std::string& topic, const std::string& payload,
                 int qos = 0, bool retain = false);
    bool Subscribe(const std::string& topic, MessageHandler h, int qos = 0);
    bool IsConnected() const;
    void SetStateHandler(StateHandler h);

private:
    struct Impl;                                        // mosquitto 类型只出现在 .cpp
    std::unique_ptr<Impl> impl_;
};
}}
```

`Stop()` 的顺序注释不是装饰：**已实测**，未先 `mosquitto_disconnect()` 就调用 `mosquitto_loop_stop(m, false)` 会挂死；正确序列 `disconnect → loop_stop → destroy → lib_cleanup` 可正常退出。

### 5.1 topic 命名（媒体段已由 `media.json` 生成，常量不手写）

```text
evs/v1/media/cmd                  ← 动作在信封头 action，不在 topic
evs/v1/media/rpy                  ← 命令结果：一条主题，用 action + seq 关联（段名 rpy，不是 reply）
evs/v1/media/report/<suffix>      ← 上行上报（事件 + 周期状态）：
                                     suffix ∈ started|stopped|error|heartbeat|stats|offline
evs/v1/upgrade/cmd                ← 动作 upgrade.check/download/apply
evs/v1/upgrade/evt/<suffix>       ← suffix ∈ progress|done|failed
evs/v1/comm/cmd                   ← 动作 comm.health
evs/v1/comm/evt/<suffix>          ← suffix ∈ peer_online|peer_offline
```

生成物（`src/comm/protocol/media_protocol_gen.h`）里的常量：
`kMediaTopicRoot` / `kMediaTopicCmd` / `kMediaTopicReply` / `kMediaTopicReport` +
两个 `...#Wildcard`；上报完整 topic 用 `MediaReportTopic(action)` 取。

★ 约定：`evs/<协议版本>/<组件>/<方向>[/<子主题>]`；media 只有 **`cmd` 下发命令、
`rpy` 回报命令结果、`report` 上报状态**三个方向（`reply` 的段名是 `rpy`）。
**方向段后面不再带动作** —— 动作是信封头 `action` 字段（`u16` 编号），topic 再带一个就是
双重寻址。`<子主题>` 只用于 `report` 的上报名（它决定 QoS / retain 策略，属于上报语义）。

★ 2026-12-03：media 原来的第四方向 `evt`（`evs/v1/media/evt/<suffix>`）已删除，
6 条成员整体并入 `report` / `reports[]`（编号、suffix、qos、retain 不变，只换主题段）。
`upgrade` / `comm` 的 `evt` 是各自组件的事，未受影响 —— 见 `src/comm/protocol/README.md` §4.1。

★ topic 第 3 段与信封头 `component` **同源**（`media.json` 里 `transport` 和 `component`
是同一个文件的键），收包侧必须 `cmd::CheckTopicComponent()` 交叉自检，否则跨进程越权。

### 5.2 payload 约定

- 统一 JSON（复用 `src/common/json.hpp`，nlohmann 单头）；**不引入 protobuf/msgpack**（HANDOFF 硬约束：不引入 `install/` 中不存在的新库）。
- 必带字段：`v`（协议版本）、`ts`（毫秒时间戳）、`src`（进程名）。
- 单条建议 ≤ 4 KB；大块数据（帧、升级包）走文件路径，只把**句柄或路径**放进消息。
- **完整 topic 表（含 `sys/` / `sensor/` 域）、payload 字段表、连接参数与三条回调约束已定稿在 [DESIGN_IPC.md](DESIGN_IPC.md) §5**；同机高频（>10 Hz）不走 MQTT，走 §6 的 UDP 或 §7 的共享内存环。

## 6. 第三方依赖现状（已实测，2026-11-12）

| 项 | 事实 |
| --- | --- |
| mosquitto | `2.0.22` 源码构建，前缀 `install/rk3588`；`bin/{mosquitto_pub,mosquitto_sub,mosquitto_rr,mosquitto_passwd}`、`sbin/mosquitto`（broker）、`etc/mosquitto/mosquitto.conf` |
| mosquitto 开关 | `WITH_TLS=ON` · `WITH_CJSON=OFF` · `WITH_UNIX_SOCKETS=ON` · `DOCUMENTATION=OFF` |
| libmosquitto | `libmosquitto.so.2.0.22`（SONAME `libmosquitto.so.1`），`NEEDED`：`libssl.so.3`/`libcrypto.so.3` → **动态**依赖 SSL |
| OpenSSL | `3.5.4`（`OpenSSL 3.5.4 30 Sep 2025`），源码 `3rdparty/rk3588/openssl-openssl-3.5.4`，装入 `install/rk3588` |
| OpenSSL 产物 | `libssl.so.3`（1252184 B）、`libcrypto.so.3`（6873736 B）、`libssl.a`、`libcrypto.a`、`include/openssl/*`、`lib/engines-3/`、`lib/cmake/`；**无 `openssl.pc`** |
| 与系统库的关系 | 非系统库拷贝：系统 `libssl.so.3` 为 630720 B、`libcrypto.so.3` 为 4053144 B，inode 与 mtime 均不同 |
| 符号兼容性 | `libmk_api.so` 仅需 `OPENSSL_3.0.0`；3.5.4 提供 `OPENSSL_3.0.0/3.0.3/3.0.8/3.0.9/3.1.0/3.2.0/3.3.0/3.4.0/3.5.0`（超集）→ 链接期不缺符号 |
| FFmpeg | `libavformat/libavcodec/...` 的 `NEEDED` 中**无** ssl/crypto，TLS 不相关 |

> 版本选择依据：3.5 是 LTS 分支（支持到 2030-04-08），3.5.4 是 2025 年最后一个补丁版，含 CVE-2025-9230/9231/9232 修复（其中 9231 是 64 位 ARM 上 SM2 的时序侧信道，与 RK3588 直接相关）。

需要注意的两点：

1. `install/rk3588/lib` 里放了 `libssl.so.3`，而运行脚本把该目录放进 `LD_LIBRARY_PATH`，**等效于全局把系统 OpenSSL 3.0.2 替换为 3.5.4**（含 ZLMediaKit 的 `libmk_api.so`）。符号层面兼容（见上表），但属于运行面变更，需实测；本次决定**暂不隔离**。
2. 缺 `openssl.pc` 意味着 pkg-config 找不到；CMake 侧改用 `lib/cmake/` 或显式变量：

```cmake
set(OPENSSL_ROOT_DIR ${CMAKE_SOURCE_DIR}/install/${TARGET_PLATFORM})
find_package(OpenSSL REQUIRED)          # 需要静态时再加 OPENSSL_USE_STATIC_LIBS ON
```

## 7. 落地顺序（4 步，每步可独立编译验证；★ = 2026-11-14 已落地）

| 步骤 | 动作（计划 → 实际） | 状态 | 验证方式（实际跑过的） |
| --- | --- | --- | --- |
| 1 ★ | `src/common/comm/` → **实际 `src/comm/`**（`comm_base` / `udp_comm` / `mqtt_comm` / `comm_manager` + `cmake/FindMosquitto.cmake`）；`comm_api` 只编库、不挂可执行 | **已落地** | `make` 0 error；`bash scripts/tests/run_t6_comm.sh` → 43 项 PASS（TESTLOG §5.21） |
| 2 ★ | `src/media/` → **实际 `src/main/media/`**：`media_service.{h,cpp}`（从 `main.cpp` 抽出）+ `main_media.cpp` → `evs_media`；兼容壳保留 | **已落地** | `make run-media` 4 路出帧 `[print3] 实测=23.82fps`、`FreeMem: 释放 50 块`、正常退出；`make run` 输出一致（TESTLOG §5.22） |
| 3 ★ | `src/comm/` → **实际 `src/main/comm/`**：`main_comm.cpp` 读 `config/comm.json` → `CommManager` 建通道 → 打印收发/状态；**broker 拉起与守护未做**（仍手工起或 systemd） | **部分落地** | `make run-comm` + 临时 broker：`通道=cmd → running`，收到 `evs/v1/media/evt/heartbeat`（`size=17`）；无 broker 时只告警不退出（TESTLOG §5.22） |
| 4 | `src/upgrade/` 骨架：订阅 `upgrade/cmd/check`，回 `upgrade/evt/done` | **未开始** | 手动 `mosquitto_pub` 一条 cmd，观察 evt 回包 |
| 5（新增） | 进程可选编译：`EVS_PROCESS`（`src/main/CMakeLists.txt`）+ `make media` / `comm` / `proc` / `run-media` / `run-comm` | **已落地** | `-DEVS_PROCESS=media` / `comm` 两棵独立构建树产物正确（未选中的 target 仍可用 `--target` 构建）；`make proc PROC=comm` 持久生效（TESTLOG §5.22） |

每步完成后：按 [TESTLOG.md](../history/TESTLOG.md) 写 L2 记录（改代码/改配置没记录 = 未验证），并同步 [HANDOFF.md](../HANDOFF.md) §1.4 目录地图与 §1.9 任务索引、[ARCHITECTURE.md](../ARCHITECTURE.md) 的进程拓扑一节。

## 8. 已确认的构建坑（避免重复踩）

| 现象 | 根因 | 处理 |
| --- | --- | --- |
| mosquitto `make install` 卡在文档/man page | 默认构建文档需要 `xsltproc` | 加 `-DDOCUMENTATION=OFF` |
| `mosquitto_loop_stop(m, false)` 挂死 | 未先 `mosquitto_disconnect()` | 严格按 `disconnect → loop_stop → destroy → lib_cleanup` |
| `libmosquitto.so.1 => not found` | 非标准安装前缀 | 运行时带 `LD_LIBRARY_PATH=install/rk3588/lib` |
| 静态链 ssl 报 `relocation ... recompile with -fPIC` | 静态 `.a` 未用 PIC 编译 | OpenSSL 配置加 `-fPIC` |
| `find_library` 选到 `.so` 而非 `.a` | `libssl.a` 与 `libssl.so.3` 并存 | 需静态时显式给 `.a` 路径或 `-DOPENSSL_USE_STATIC_LIBS=TRUE` |
| aarch64 上 TLS 性能异常低 | 构建时加了 `no-asm`，丢失 ARMv8 AES/SHA 加速 | 不要加 `no-asm` |

## 9. 待确认项

1. `evs_comm` 是否自己 `fork/exec` 拉起 broker（形态 A），还是 broker 由 systemd/容器入口单独拉起（形态 B）。→ **暂按形态 B**：当前 `evs_comm` 只连 broker，不拉起、不守护；拉起/守护列为后续 TODO。
2. 三个可执行命名：`evs_media / evs_comm / evs_upgrade`（与 `evs/v1` topic 前缀一致）还是沿用 `EdgeVisionService` 系列。→ **已定（2026-11-14）**：新进程用 `evs_media` / `evs_comm`（升级预留 `evs_upgrade`）；`EdgeVisionService` 仅作为兼容壳保留。
3. 媒体进程迁移后，`testnode` 是否保留为调试入口（建议保留至三进程稳定后）。→ 现状：`src/main/test/` 仍未接入构建，保留在源码里。
4. 通信对象是否需要 QoS 1 / retain 语义（影响 broker 配置与消息去重策略）。→ 配置项已预留（`CommConfig::qos` / `retain`），策略未定。

## 10. 变更记录

| 日期 | 变更 |
| --- | --- |
| 2026-11-12 | 初版：记录三进程拆分目标、目标目录结构、`platform`/`pipeline` 不迁入 `media/` 的三条理由与判断规则、通信对象接口草案、topic 与 payload 约定、OpenSSL 3.5.4 / mosquitto 2.0.22 实测现状、4 步落地顺序与已知构建坑 |
| 2026-11-14 | 通信库落地（`src/comm/` → `comm_api`）与**两个进程入口拆分**（`src/main/media/` → `evs_media`、`src/main/comm/` → `evs_comm`；兼容壳 `EdgeVisionService` 复用 `media_service`）；新增进程可选编译（`EVS_PROCESS` + `make media/comm/proc/run-*`）。§2 补「实际落地与计划差异」、§4 目录列改为「计划 → 实际」、§7 步骤表补状态与实测证据、§9 第 1/2 项定论 |

[返回 ROADMAP](ROADMAP.md) · [返回 README](../../README.md)
