#ifndef EVS_MAIN_MEDIA_MEDIA_COMMAND_BRIDGE_H
#define EVS_MAIN_MEDIA_MEDIA_COMMAND_BRIDGE_H

// ============================================================
// 媒体进程的命令通道：MQTT 订阅 evs/v1/media/cmd/# → 分发到三类节点
//
// 这就是 src/comm/protocol/README.md §5 那条链路的落地实现：
//
//   MQTT 收包（订阅 kMediaTopicCmdWildcard）
//     → CommManager 统一回调（**只入队**，不做解码 —— src/comm/README.md §5 第 1 条）
//     → 主循环 drain()（脱离了接收线程，可以慢慢解码）
//     → cmd::ParseTopic           取组件段 / 方向段，方向必须 == kCmd
//     → cmd::CheckTopicComponent  topic 与信封头交叉自检（防跨进程越权）
//     → cmd::Decode(JsonWire)     信封：v / component / action / msg
//     → cmd::DecodeMediaCommand   参数级校验 + selector 归一化
//     → 按 media.json 的 commands[].node（cmd::NodeTarget）选目标节点类型：
//         osd    → OsdNode   （collect_osd；还支持 query / save 两个动作型命令）
//         vpss   → VpssNode  （collect_vpss；zoom.ratio → hot_apply_patch）
//         record → RecordNode（collect_record；record.enable → hot_apply_patch）
//       channel 精确匹配（0xFFFF = 遍历全部；找不到 → kNoChannel）
//     → cmd::MediaParamToPatch → node->hot_apply_patch
//        或 kOsdQuery → hot_dump()（只进日志，不进回执）/ kOsdSave → hot_save_now()
//     → cmd::EncodeResultJson → SendText → kMediaTopicReply（/rpy）
//
// ★ 为什么"落到哪类节点"由协议表回答而不是在这里按编号段判断（2026-12-09）：
//   改造前本文件**假设所有命令都是 OSD**（collect_osd + OsdNode::hot_apply_patch）。
//   加变倍 / 录像命令后这个假设就错了；而按"0x0120 一定是 vpss"去猜是又一处
//   协议真源之外的知识（换人加 0x0140 时没人会回来改这里）。所以归属写进
//   media.json，生成成 ParamSpec::node，生成期还有白名单校验。
//
// 为什么要把解码搬到主循环（而不是在收包回调里直接做）：
//   · 回调跑在**接收线程**里，且每对象只有一条 —— 在里面做 JSON 解析 + 改 OSD 参数
//     会同时拖慢「收下一帧命令」和「OSD 热更」（OsdParams 要拿写锁）。
//   · 队列天然给出背压边界：broker 灌爆时丢最旧的并计数，不会无界吃内存。
//
// 为什么 role 用 kServer（不是 broker）：
//   libmosquitto 只提供客户端 API，broker 是独立进程（install/<平台>/sbin/mosquitto）。
//   `CommRole` 表达的是「业务拓扑里扮演谁」，media 是**命令的接收方** = 被动收的一端。
//   ★ 对 MQTT 后端而言，这个字段唯一的实际作用是决定**默认** topic / topic_pub；
//     我们两个都显式给（cmd 通配 / rpy），所以 kServer 与 kClient 的运行行为一致，
//     这里选 kServer 是为了让日志读起来符合拓扑直觉。
//
// 配置（不新增配置文件，避免动 NodeConfigManager —— 那是另一个任务）：
//   EVS_MQTT_HOST    broker 地址，默认 127.0.0.1
//   EVS_MQTT_PORT    broker 端口，默认 1883
//   EVS_MEDIA_COMM   0 = 完全不启用命令通道（无 broker 的机器 / 只测视频链路时用）
//
// P3 起同一个通道还负责**上行**（2026-12-06）：媒体主循环每轮把 AiNode 攒下的
// 检测结果取走，发到 `evs/v1/media/report/detect`（QoS/retain 取自 media.json 的
// reports 表，不手写）。为什么不用第二条通道：report 的设计就是「一条通道装全部上报」
// （见 media.json 的 notes），多开一条既多一个 MQTT 连接，又要处理"自己订阅自己"。
// 为什么不在 AiNode 里直接 publish：publish 只许在媒体主循环里做（comm/README §5）。
// ============================================================

#include <cstddef>
#include <mutex>
#include <string>
#include <vector>

// ★ 这两个类型都在**全局命名空间**（pipeline_builder.h / module_osd.h 没有 namespace），
//   所以前向声明必须放在 namespace evs 外面 —— 写进 evs::media 里会造出一个
//   evs::media::PipelineSet，与真正的 ::PipelineSet 是两个不相干的类型。
struct PipelineSet; // pipeline_builder.h（这里只持引用，不展开定义）
class OsdNode;      // module_osd.h
class AiNode;       // module_ai.h（P3：检测结果的上报源头；dynamic_cast 用）
class VpssNode;     // module_vpss.h（zoom.ratio 的落点，2026-12-09）
class RecordNode;   // module_record.h（record.enable 的落点，2026-12-09）

namespace evs
{
namespace comm
{
struct CommFrame;
class CommBase;
} // namespace comm

namespace media
{

// 一条待处理的入站命令（回调线程写 queue_，主线程 drain() 取）
struct InboundCommand
{
    std::string topic;   // 完整主题（ParseTopic 要用到方向段）
    std::string payload; // JSON 文本（回调里已拷走，CommFrame::data 只在回调期间有效）
};

class MediaCommandBridge
{
public:
    // sets 必须在整个运行期保持有效（bridge 只持引用；media_service.cpp 的局部变量
    // 生命周期覆盖 start→stop 全程，符合要求）。
    explicit MediaCommandBridge(const std::vector<PipelineSet> &sets);
    ~MediaCommandBridge();

    MediaCommandBridge(const MediaCommandBridge &) = delete;
    MediaCommandBridge &operator=(const MediaCommandBridge &) = delete;

    // 建通道并 Start。返回 false 时**只写 last_error()，不影响视频链路**
    // （与「单链构建失败只告警」同一策略：通信挂了不该让摄像头停摆）。
    bool start();

    // Stop + 从 CommManager 注销自己的通道（只动自己那一条，不碰 StopAll）。
    void stop();

    // 主循环每轮调用一次：把队列里的命令全部处理掉（含回执），
    // 顺带把 AiNode 攒下的检测结果发到 `evs/v1/media/report/detect`（P3）。
    // 返回本轮处理的**命令**条数（日志/测试用；上报条数见 reports_sent()）。
    size_t drain();

    // 是否真的建起了通道（false = 被 EVS_MEDIA_COMM=0 关掉，或 start 失败）
    bool enabled() const { return chan_ != NULL; }

    // 通道名（CommManager 里的注册名），未启用时为空
    std::string channel_name() const;

    std::string last_error() const;

    // 累计丢弃的入站命令数（队列满时丢最旧的）—— 背压可观测性
    size_t dropped_count() const;

    // ---- P3：上行 report.detect 的计数（媒体主循环 / 退出日志 / T11 断言用）----
    size_t reports_sent() const;    // 成功 publish 的条数
    size_t reports_failed() const;  // publish 失败（未连接 / broker 拒）
    size_t reports_dropped() const; // 通道不可用而直接丢掉的条数

private:
    // 收包回调（接收线程里跑）：只拷 payload 入队，不做任何解码/业务（README §5 第 1 条）
    void on_frame(const std::string &name, const evs::comm::CommFrame &frame);

    // 启动期/运行期连不上时的重试（Start() 失败 = 接收线程没起 = 库内重连跑不到）
    void maybe_reconnect();

    // 处理一条：解码 → 分发 → 回执。失败只打日志（回调/主循环都不该被一条坏命令打断）。
    void handle_one(const InboundCommand &item);

    // 按 channel 收集目标 OSD 节点（kChannelAll = 本进程全部）
    void collect_osd(unsigned int channel, std::vector<OsdNode *> *out) const;

    // 同理收集 vpss / record 节点（2026-12-09：命令不再只落到 OSD，
    // 落到哪一类由 media.json 的 commands[].node 决定 —— cmd::NodeTarget）
    void collect_vpss(unsigned int channel, std::vector<VpssNode *> *out) const;
    void collect_record(unsigned int channel, std::vector<RecordNode *> *out) const;

    // 收集本进程全部 AiNode（按类型，不按名字 —— 与 collect_osd 同口径）
    void collect_ai(std::vector<AiNode *> *out) const;

    // P3：把 AiNode 待上报的检测结果取走并发布到 report/<suffix=detect>。
    //   · 取走 = 清空节点侧队列（**有界**，见 module_ai.cpp kMaxPendingReports）
    //   · 通道未启用 / 未连接 → 丢弃并计数（上报失败不许影响视频链路）
    //   · 信封与命令回执同构（v / component / action / msg），体见 DESIGN_AI §6.3
    void publish_reports();

    const std::vector<PipelineSet> &sets_;

    evs::comm::CommBase *chan_; // 由 CommManager 持有，这里**不要 delete**

    mutable std::mutex mtx_;             // 只保护 queue_ / dropped_ / last_error_ / 上报计数
    std::vector<InboundCommand> queue_;

    size_t dropped_;
    size_t reports_sent_;
    size_t reports_failed_;
    size_t reports_dropped_;
    std::string last_error_;

    long long next_retry_ms_; // 下一次允许重连的单调时钟（ms）；0 = 随时可试
    int retry_delay_ms_;      // 当前退避间隔（成功后复位 1000）
};

} // namespace media
} // namespace evs

#endif // EVS_MAIN_MEDIA_MEDIA_COMMAND_BRIDGE_H
