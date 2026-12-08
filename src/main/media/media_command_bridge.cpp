#include "media_command_bridge.h"

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>

#include <json.hpp>

#include "cmd_protocol.h"
#include "comm_manager.h"
#include "comm_types.h"
#include "media_protocol.h"
#include "module_ai.h"       // P3：AiNode::drain_reports（上报源头）
#include "module_osd.h"
#include "module_record.h"   // 2026-12-09：record.enable 的落点
#include "module_vpss.h"     // 2026-12-09：zoom.ratio 的落点
#include "pipeline_builder.h"

namespace evs
{
namespace media
{

namespace
{

// 队列上限：一条命令最多 16 KB（kMaxPayloadBytes），64 条 ≈ 1 MB 封顶。
// 超了丢**最旧**的 —— 命令是"当前想要什么"，旧命令过期比新命令丢了好。
const size_t kMaxQueuedCommands = 64;

// 启动期连不上 broker 的重试上限（与 evs_comm 的 main 同值，见 src/comm/README.md §9 第 8 条）
const int kRetryMaxDelayMs = 30000;

std::string EnvString(const char *key, const std::string &def)
{
    // std::getenv 与 setenv 不互斥，这里只在启动期单线程调用，安全。
    const char *v = std::getenv(key);
    return (v != NULL && v[0] != '\0') ? std::string(v) : def;
}

int EnvInt(const char *key, int def)
{
    const std::string text = EnvString(key, "");
    if (text.empty())
        return def;
    const long v = std::strtol(text.c_str(), NULL, 10);
    return (v > 0 && v <= 65535) ? static_cast<int>(v) : def;
}

bool EnvDisabled(const char *key)
{
    const std::string v = EnvString(key, "1");
    return v == "0" || v == "off" || v == "false" || v == "no";
}

long long NowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

// 上报信封里的 ts 用**墙钟**（epoch ms），与 frame_ts（帧采集时间，同样是 epoch ms）
// 同一时间基准 —— 两个不同基准的时间戳放进一条报文，下游没法算延迟，也读不懂。
// 注意：NowMs()（steady_clock）只用于本进程内的超时/退避比较，不能混用。
long long NowEpochMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

// 按 channel + 节点类型收集（collect_osd / collect_vpss / collect_record 共用一份）。
// 为什么用模板而不是三份循环：channel 过滤的口径（kChannelAll = 全部；否则精确匹配）
// 只能有一份 —— 复制三遍之后，改口径时漏掉一处就是"某类命令只作用于一路"的怪 bug。
template <typename NodeT>
void CollectNodes(const std::vector<PipelineSet> &sets, unsigned int channel,
                  std::vector<NodeT *> *out)
{
    if (out == NULL)
        return;
    for (size_t i = 0; i < sets.size(); ++i)
    {
        const PipelineSet &set = sets[i];
        if (channel != evs::cmd::kChannelAll &&
            static_cast<unsigned int>(set.channel) != channel)
            continue;
        for (size_t j = 0; j < set.nodes.size(); ++j)
        {
            // 按类型而不是节点名判断：命名是配置里的事，改名不该让分发失效
            NodeT *node = dynamic_cast<NodeT *>(set.nodes[j].get());
            if (node != NULL)
                out->push_back(node);
        }
    }
}

// 把编译好的一条 patch 施到一组同类节点上（VpssNode / RecordNode 的
// hot_apply_patch 签名一致）。返回成功数，首个失败原因写进 *first_err。
// 为什么用模板而不是给两个节点加公共基类：两者只共享这一个方法，
// 为此动 pipeline 的节点继承树（OsdNode / AiNode 都会跟着）代价远大于收益。
template <typename NodeT>
int ApplyPatchToNodes(const std::vector<NodeT *> &nodes, const std::string &patch,
                      std::string *first_err)
{
    int ok_count = 0;
    for (size_t i = 0; i < nodes.size(); ++i)
    {
        std::string node_err;
        if (nodes[i]->hot_apply_patch(patch, &node_err))
        {
            ++ok_count;
            continue;
        }
        if (first_err != NULL && first_err->empty())
            *first_err = nodes[i]->get_full_name() + ": " +
                         (node_err.empty() ? std::string("（无原因）") : node_err);
    }
    return ok_count;
}

} // namespace

MediaCommandBridge::MediaCommandBridge(const std::vector<PipelineSet> &sets)
    : sets_(sets), chan_(NULL), dropped_(0), reports_sent_(0), reports_failed_(0),
      reports_dropped_(0), next_retry_ms_(0), retry_delay_ms_(1000)
{
}

MediaCommandBridge::~MediaCommandBridge()
{
    stop(); // 幂等：析构时确保接收线程已停，否则回调里的 this 已经失效（UAF）
}

std::string MediaCommandBridge::channel_name() const
{
    return (chan_ != NULL) ? chan_->name() : std::string();
}

std::string MediaCommandBridge::last_error() const
{
    std::lock_guard<std::mutex> lock(mtx_);
    return last_error_;
}

size_t MediaCommandBridge::dropped_count() const
{
    std::lock_guard<std::mutex> lock(mtx_);
    return dropped_;
}

size_t MediaCommandBridge::reports_sent() const
{
    std::lock_guard<std::mutex> lock(mtx_);
    return reports_sent_;
}

size_t MediaCommandBridge::reports_failed() const
{
    std::lock_guard<std::mutex> lock(mtx_);
    return reports_failed_;
}

size_t MediaCommandBridge::reports_dropped() const
{
    std::lock_guard<std::mutex> lock(mtx_);
    return reports_dropped_;
}

// ---------- 收包回调（接收线程）：只入队 ----------
void MediaCommandBridge::on_frame(const std::string &name, const evs::comm::CommFrame &frame)
{
    (void)name; // 本 bridge 只建一条通道，通道名无需区分

    InboundCommand item;
    item.topic = frame.topic;
    if (frame.data != NULL && frame.size > 0)
        item.payload.assign(reinterpret_cast<const char *>(frame.data), frame.size);

    std::lock_guard<std::mutex> lock(mtx_);
    if (queue_.size() >= kMaxQueuedCommands)
    {
        queue_.erase(queue_.begin()); // O(n) 但 n<=64，不值得为它上环形缓冲
        ++dropped_;
    }
    queue_.push_back(item);
}

// ---------- 建通道 ----------
bool MediaCommandBridge::start()
{
    if (EnvDisabled("EVS_MEDIA_COMM"))
    {
        std::cout << "[media/comm] 命令通道已按 EVS_MEDIA_COMM=0 关闭"
                     "（视频链路不受影响）"
                  << std::endl;
        return false;
    }
    if (chan_ != NULL)
        return chan_->running(); // 幂等

    evs::comm::CommManager &mgr = evs::comm::CommManager::getInstance();

    // ★ 回调必须在 Start 之前注册（src/comm/README.md §5 第 3 条：运行期替换无同步保护）
    mgr.SetReceiveCallback([this](const std::string &name, const evs::comm::CommFrame &frame) {
        on_frame(name, frame);
    });

    evs::comm::CommConfig cfg;
    cfg.name = "media-cmd";
    cfg.type = evs::comm::CommType::kMqtt;
    // MQTT 的 kServer 不是 broker（broker 是独立进程），而是"被动接收命令的一端"
    cfg.role = evs::comm::CommRole::kServer;
    cfg.host = EnvString("EVS_MQTT_HOST", "127.0.0.1");
    cfg.port = EnvInt("EVS_MQTT_PORT", 1883);
    // ★ 两处主题都取生成常量：手写字符串必漂（topic 的组件段与 component 同源）
    cfg.topic = evs::cmd::kMediaTopicCmdWildcard; // 订阅：evs/v1/media/cmd/#
    cfg.topic_pub = evs::cmd::kMediaTopicReply;   // 回执：evs/v1/media/rpy
    cfg.client_id = "";                            // 空 = evs-comm-<pid>-<序号>
    cfg.keepalive_sec = 30;
    cfg.qos = 1;      // 回执要可靠（at least once）；订阅固定 QoS0，见 comm_types.h
    cfg.retain = false;
    cfg.reconnect_delay_ms = 1000;
    cfg.recv_timeout_ms = 200; // 决定 Stop() 的响应延迟

    chan_ = mgr.Create(cfg);
    if (chan_ == NULL)
    {
        std::lock_guard<std::mutex> lock(mtx_);
        last_error_ = mgr.last_error();
        std::cerr << "[media/comm] 创建命令通道失败: " << last_error_ << std::endl;
        return false;
    }

    if (!chan_->Start())
    {
        std::lock_guard<std::mutex> lock(mtx_);
        last_error_ = chan_->last_error();
        retry_delay_ms_ = cfg.reconnect_delay_ms;
        next_retry_ms_ = NowMs() + retry_delay_ms_;
        std::cerr << "[media/comm] 通道已建但连不上 broker（" << last_error_
                  << "）→ 主循环按 reconnect_delay_ms 指数退避重试；视频链路不受影响"
                  << std::endl;
        return false;
    }

    std::cout << "[media/comm] 命令通道已启动: 订阅 " << cfg.topic << " → 回执发 "
              << cfg.topic_pub << "（broker " << cfg.host << ":" << cfg.port << "）"
              << std::endl;
    return true;
}

// ---------- 注销通道 ----------
void MediaCommandBridge::stop()
{
    if (chan_ == NULL)
        return;

    const std::string name = chan_->name();
    chan_ = NULL; // Destroy 之后指针立刻失效，先置空避免任何后续访问
    // Destroy 内部先 Stop 再 delete：Stop 会 join 接收线程，之后回调不会再进来
    evs::comm::CommManager::getInstance().Destroy(name);
    std::cout << "[media/comm] 命令通道已停止（" << name << "）" << std::endl;
}

// ---------- 主循环每轮调用：重连检查 + 处理队列 ----------
void MediaCommandBridge::maybe_reconnect()
{
    if (chan_ == NULL || chan_->running())
        return;
    if (chan_->state() != evs::comm::CommState::kError)
        return; // kStopped 等中间态不插手

    const long long now = NowMs();
    if (now < next_retry_ms_)
        return;

    if (chan_->Start() && chan_->running())
    {
        std::cout << "[media/comm] 重连成功，命令通道恢复（订阅 "
                  << evs::cmd::kMediaTopicCmdWildcard << "）" << std::endl;
        retry_delay_ms_ = 1000;
        next_retry_ms_ = 0;
        return;
    }

    std::string why;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        last_error_ = chan_->last_error();
        why = last_error_;
    }
    const int next = (retry_delay_ms_ * 2 > kRetryMaxDelayMs) ? kRetryMaxDelayMs
                                                             : retry_delay_ms_ * 2;
    std::cerr << "[media/comm] 仍连不上 broker（" << why << "），" << next << " ms 后重试"
              << std::endl;
    retry_delay_ms_ = next;
    next_retry_ms_ = now + next;
}

size_t MediaCommandBridge::drain()
{
    // ★ 重连放在这里而不是只靠 start()：Start() 失败 = 接收线程没起 =
    //   MqttComm::ReceiveLoop() 里的运行期重连永远跑不到（BUG_CASES B19 的教训）。
    maybe_reconnect();

    // P3：上行先把 AiNode 攒下的检测结果发出去（**在主循环里**，不在节点线程里）。
    // 放在命令处理之前：命令可能改 OSD 参数，但上报只关心检测结果，顺序无关。
    publish_reports();

    std::vector<InboundCommand> batch;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        if (queue_.empty())
            return 0;
        batch.swap(queue_); // 锁外处理：解码 / 施效可能拿 OsdParams 的写锁
    }
    for (size_t i = 0; i < batch.size(); ++i)
        handle_one(batch[i]);
    return batch.size();
}

// ---------- 一条命令：解码 → 校验 → 分发 → 回执 ----------
void MediaCommandBridge::handle_one(const InboundCommand &item)
{
    std::string err;

    // ① 主题 → 组件段 / 方向段（cmd 方向没有业务后缀）
    evs::cmd::TargetProcess topic_comp = evs::cmd::TargetProcess::kInvalid;
    evs::cmd::TopicDir dir = evs::cmd::TopicDir::kCmd;
    if (!evs::cmd::ParseTopic(item.topic.data(), item.topic.size(), &topic_comp, &dir, &err))
    {
        std::cerr << "[media/comm] 丢弃（主题不合法）: " << err << std::endl;
        return;
    }
    if (dir != evs::cmd::TopicDir::kCmd)
    {
        std::cerr << "[media/comm] 丢弃（方向段是 " << evs::cmd::ToString(dir)
                  << "，本通道只收 cmd）: " << item.topic << std::endl;
        return;
    }

    // ② 信封（v / component / action / msg）
    evs::cmd::CmdMessage msg;
    evs::cmd::CmdError code = evs::cmd::CmdError::kOk;
    if (!evs::cmd::Decode(evs::cmd::JsonWire{item.payload}, &msg, &code, &err))
    {
        // 信封都解不出来 → 不知道 action / seq，没法关联回执，只能记日志
        std::cerr << "[media/comm] 丢弃（信封解码失败: " << evs::cmd::ToString(code)
                  << "）: " << err << std::endl;
        return;
    }

    // 回执统一走这里：头的 component / action / seq 原样回带，订阅方靠 action+seq 关联
    const auto send_result = [this, &msg](unsigned int ch, evs::cmd::CmdError c,
                                          const std::string &e, bool dirty) {
        // seq == 0 = 调用方不要求关联回执（Envelope::seq 注释 / protocol/README.md §5）：
        // 回执里不带 seq 就没人能把它对上请求，发出去纯属噪声 → 静默不回。
        // 反过来说：想收回执就必须带 seq >= 1。
        if (msg.hdr.seq == 0)
        {
            std::cout << "[media/comm] seq=0（不要求回执）→ 不回执，code="
                      << evs::cmd::ToString(c) << std::endl;
            return;
        }

        evs::cmd::CmdResult res;
        res.hdr = msg.hdr;
        res.body.channel = static_cast<uint16_t>(ch);
        res.body.code = c;
        res.body.err = e;
        res.body.gen = 0; // 注 1：OsdNode 还没转出 generation（protocol/README.md §5）
        res.body.dirty = dirty;

        if (chan_ == NULL)
        {
            std::cerr << "[media/comm] 回执未发（通道未启用）: " << evs::cmd::ToString(c)
                      << std::endl;
            return;
        }
        const std::string json = evs::cmd::EncodeResultJson(res);
        if (!chan_->SendText(json))
        {
            std::cerr << "[media/comm] 回执发送失败: " << chan_->last_error() << std::endl;
            return;
        }
        std::cout << "[media/comm] 回执 → " << evs::cmd::kMediaTopicReply
                  << "  code=" << evs::cmd::ToString(c) << " seq=" << msg.hdr.seq << std::endl;
    };

    // ③ topic 与信封头交叉自检（防"主题 media、头 comm"的跨进程越权）
    if (!evs::cmd::CheckTopicComponent(item.topic.data(), item.topic.size(),
                                       msg.hdr.component, &err))
    {
        std::cerr << "[media/comm] 丢弃：" << err << std::endl;
        return;
    }

    // ④ 参数级校验 + selector 归一化（三个 Decode 入口共用这一份，与线格式无关）
    evs::cmd::MediaCommand mc;
    if (!evs::cmd::DecodeMediaCommand(msg, &mc, &code, &err))
    {
        std::cout << "[media/comm] 拒绝 "
                  << evs::cmd::ActionName(msg.hdr.component, msg.hdr.action) << ": " << err
                  << std::endl;
        send_result(msg.body.channel, code, err, false);
        return;
    }

    // ④.1 这条命令落到哪一类节点？**由协议表回答**（media.json 的 commands[].node），
    //      不在分发器里按编号段猜 —— 那是又一处"协议真源之外的知识"。
    //      DecodeMediaCommand 已经保证 spec 非空（未知 action 在那里就被拒了）。
    const evs::cmd::ParamSpec *spec =
        evs::cmd::FindMediaParam(static_cast<uint16_t>(mc.param));
    const evs::cmd::NodeTarget target = (spec != NULL) ? spec->node : evs::cmd::NodeTarget::kOsd;

    // ⑤ 找目标节点：channel 精确匹配，kChannelAll = 本进程全部
    std::vector<OsdNode *> osd_nodes;
    std::vector<VpssNode *> vpss_nodes;
    std::vector<RecordNode *> record_nodes;
    size_t total = 0;
    switch (target)
    {
    case evs::cmd::NodeTarget::kOsd:
        collect_osd(mc.channel, &osd_nodes);
        total = osd_nodes.size();
        break;
    case evs::cmd::NodeTarget::kVpss:
        collect_vpss(mc.channel, &vpss_nodes);
        total = vpss_nodes.size();
        break;
    case evs::cmd::NodeTarget::kRecord:
        collect_record(mc.channel, &record_nodes);
        total = record_nodes.size();
        break;
    }
    if (total == 0)
    {
        const std::string why = "没有 channel=" +
                                std::to_string(static_cast<unsigned int>(mc.channel)) +
                                " 的 " + evs::cmd::ToString(target) + " 节点";
        std::cout << "[media/comm] 拒绝 "
                  << evs::cmd::ActionName(msg.hdr.component, msg.hdr.action) << ": " << why
                  << std::endl;
        send_result(mc.channel, evs::cmd::CmdError::kNoChannel, why, false);
        return;
    }

    // ⑥ 逐节点施效。三类节点的 hot_apply_patch 签名一致，OSD 额外有动作型命令
    //    （query / save）与 dirty 概念；非 OSD 的 patch 一次编译、多处复用。
    int ok_count = 0;
    bool any_dirty = false;
    std::string first_err;

    if (target == evs::cmd::NodeTarget::kOsd)
    {
        for (size_t i = 0; i < osd_nodes.size(); ++i)
        {
            OsdNode *node = osd_nodes[i];
            const std::string who = node->get_full_name();
            std::string node_err;
            bool ok = false;

            if (!evs::cmd::IsPatchParam(mc.param))
            {
                // 动作型命令由分发器直接调，不编译成 patch（IsPatchParam 的契约）
                if (mc.param == evs::cmd::MediaParam::kOsdQuery)
                {
                    // ★ dump 不进回执（易超 4 KB，protocol/README.md §6 第 7 条）→ 只进日志
                    std::cout << "[media/comm] " << who << " 当前参数: " << node->hot_dump()
                              << std::endl;
                    ok = true;
                }
                else if (mc.param == evs::cmd::MediaParam::kOsdSave)
                {
                    ok = node->hot_save_now(&node_err);
                    if (!ok && node_err.empty())
                        node_err = "hot_save_now 失败（原因见节点日志）";
                }
                else
                {
                    node_err = "该动作型命令尚未接分发器";
                }
            }
            else
            {
                std::string patch;
                evs::cmd::CmdError pcode = evs::cmd::CmdError::kOk;
                if (!evs::cmd::MediaParamToPatch(mc, &patch, &pcode, &node_err))
                    ok = false; // node_err 已带原因
                else
                    ok = node->hot_apply_patch(patch, &node_err);
            }

            if (ok)
                ++ok_count;
            else if (first_err.empty())
                first_err =
                    who + ": " + (node_err.empty() ? std::string("（无原因）") : node_err);

            if (node->hot_dirty())
                any_dirty = true;
        }
    }
    else
    {
        // vpss / record：只有 "编译 patch → hot_apply_patch" 一条路。
        // patch 只编译一次（与节点个数无关），节点侧失败原因原样回带。
        std::string patch;
        evs::cmd::CmdError pcode = evs::cmd::CmdError::kOk;
        std::string perr;
        if (!evs::cmd::MediaParamToPatch(mc, &patch, &pcode, &perr))
        {
            std::cout << "[media/comm] 拒绝 "
                      << evs::cmd::ActionName(msg.hdr.component, msg.hdr.action) << ": "
                      << perr << std::endl;
            send_result(mc.channel, pcode, perr, false);
            return;
        }

        // 两类节点用同一个模板函数施效（写法一致，避免"复制一份循环漏改一处"）
        if (target == evs::cmd::NodeTarget::kVpss)
            ok_count = ApplyPatchToNodes(vpss_nodes, patch, &first_err);
        else
            ok_count = ApplyPatchToNodes(record_nodes, patch, &first_err);
    }

    evs::cmd::CmdError code_out = evs::cmd::CmdError::kOk;
    std::string err_out;
    if (ok_count == 0)
    {
        code_out = evs::cmd::CmdError::kRejected; // 全部失败：原因来自下层原文
        err_out = first_err;
    }
    else if (ok_count < static_cast<int>(total))
    {
        err_out = std::to_string(ok_count) + "/" + std::to_string(total) +
                  " 个节点成功；首个失败 " + first_err;
    }

    std::cout << "[media/comm] " << evs::cmd::ActionName(msg.hdr.component, msg.hdr.action)
              << " ch="
              << (mc.channel == evs::cmd::kChannelAll
                      ? std::string("all")
                      : std::to_string(static_cast<unsigned int>(mc.channel)))
              << " → " << ok_count << "/" << total << " 个 "
              << evs::cmd::ToString(target) << " 节点，"
              << evs::cmd::ToString(code_out) << std::endl;

    send_result(mc.channel, code_out, err_out, any_dirty);
}

// ---------- 按 channel 收集 OSD 节点 ----------
void MediaCommandBridge::collect_osd(unsigned int channel, std::vector<OsdNode *> *out) const
{
    CollectNodes(sets_, channel, out);
}

// ---------- 按 channel 收集 vpss 节点（zoom.ratio 的落点）----------
void MediaCommandBridge::collect_vpss(unsigned int channel,
                                      std::vector<VpssNode *> *out) const
{
    CollectNodes(sets_, channel, out);
}

// ---------- 按 channel 收集 record 节点（record.enable 的落点）----------
void MediaCommandBridge::collect_record(unsigned int channel,
                                        std::vector<RecordNode *> *out) const
{
    CollectNodes(sets_, channel, out);
}

// ---------- 按类型收集 AI 节点（P3：上报源头）----------
void MediaCommandBridge::collect_ai(std::vector<AiNode *> *out) const
{
    if (out == NULL)
        return;
    for (size_t i = 0; i < sets_.size(); ++i)
    {
        const PipelineSet &set = sets_[i];
        for (size_t j = 0; j < set.nodes.size(); ++j)
        {
            AiNode *ai = dynamic_cast<AiNode *>(set.nodes[j].get());
            if (ai != NULL)
                out->push_back(ai);
        }
    }
}

// ---------- P3：上行 report.detect ----------
// 一条上报 = 信封（与回执同构）+ 体：
//   {"v":1,"component":"media","action":4102,"ts":<ms>,
//    "msg":{"ch":0,"w":1920,"h":1080,"frame_ts":…,"infer_ms":18.2,"dropped":12,
//           "boxes":[{"cls":0,"score":0.91,"x":412,"y":208,"w":96,"h":184}]}}
//   · action 只编**编号**（与 EncodeResultJson 同口径：两种线格式必须同构）
//   · ts 是进程层字段（协议层不解析，见 cmd_protocol.h）；frame_ts 是结果对应帧的
//     采集时间 —— 两者差 1~3 帧（抽帧 + 推理），下游要算端到端延迟就用这两个
//   · qos / retain 取自 reports 表（heartbeat 那种 retain=1 的上报靠这张表，
//     这里不手写数字）
void MediaCommandBridge::publish_reports()
{
    std::vector<AiNode *> nodes;
    collect_ai(&nodes);
    if (nodes.empty())
        return; // 本进程没装 ai 节点（默认配置）：一条路都不走

    std::vector<AiReport> items;
    for (size_t i = 0; i < nodes.size(); ++i)
        nodes[i]->drain_reports(&items);
    if (items.empty())
        return;

    const uint16_t action = static_cast<uint16_t>(evs::cmd::MediaReport::kReportDetect);
    const evs::cmd::ReportSpec *spec = evs::cmd::FindMediaReport(action);
    const char *topic = evs::cmd::MediaReportTopic(action);
    if (chan_ == NULL || spec == NULL || topic == NULL)
    {
        // 通道被 EVS_MEDIA_COMM=0 关掉 / 起不来：计数丢弃，不阻塞视频链路。
        // 只打一条日志（主循环 5 次/秒，逐条打会把串口打爆）。
        {
            std::lock_guard<std::mutex> lock(mtx_);
            reports_dropped_ += items.size();
            if (reports_dropped_ == items.size())
                std::cerr << "[media/comm] 上报 detect 丢弃（命令通道未启用）："
                          << "累计 " << reports_dropped_ << " 条" << std::endl;
        }
        return;
    }

    for (size_t i = 0; i < items.size(); ++i)
    {
        const AiReport &r = items[i];

        nlohmann::json j;
        j["v"] = evs::cmd::kProtocolVersion;
        j["component"] = evs::cmd::ToString(evs::cmd::TargetProcess::kMedia);
        j["action"] = action;
        j["ts"] = static_cast<long long>(NowEpochMs());

        nlohmann::json b;
        b["ch"] = r.channel;
        b["w"] = r.width;
        b["h"] = r.height;
        b["frame_ts"] = static_cast<long long>(r.ts_ms);
        // 保留 1 位小数：日志与抓包对得上就够了，不必把 float 的尾巴全写出去
        b["infer_ms"] = std::floor(static_cast<double>(r.infer_ms) * 10.0 + 0.5) / 10.0;
        b["dropped"] = r.dropped;
        nlohmann::json boxes = nlohmann::json::array();
        for (size_t k = 0; k < r.boxes.size(); ++k)
        {
            const DetBox &d = r.boxes[k];
            nlohmann::json box;
            box["cls"] = d.cls;
            box["score"] = std::floor(static_cast<double>(d.score) * 1000.0 + 0.5) / 1000.0;
            box["x"] = d.x;
            box["y"] = d.y;
            box["w"] = d.w;
            box["h"] = d.h;
            boxes.push_back(box);
        }
        b["boxes"] = boxes;
        j["msg"] = b;

        const std::string payload = j.dump();
        if (!chan_->SendTextTo(topic, payload, spec->qos, spec->retain ? 1 : 0))
        {
            std::lock_guard<std::mutex> lock(mtx_);
            ++reports_failed_;
            // 失败逐条打会把日志打爆（没 broker 时每 200 ms 一条）→ 限流
            if (reports_failed_ == 1 || (reports_failed_ % 100) == 0)
                std::cerr << "[media/comm] 上报 detect 失败（累计 " << reports_failed_
                          << "）：" << chan_->last_error() << std::endl;
            continue;
        }

        std::lock_guard<std::mutex> lock(mtx_);
        ++reports_sent_;
        if (reports_sent_ == 1)
            std::cout << "[media/comm] 上报 detect → " << topic << "（ch" << r.channel
                      << " " << r.width << "x" << r.height << " boxes=" << r.boxes.size()
                      << "；qos=" << static_cast<int>(spec->qos)
                      << " retain=" << (spec->retain ? 1 : 0) << "）" << std::endl;
    }
}

} // namespace media
} // namespace evs
