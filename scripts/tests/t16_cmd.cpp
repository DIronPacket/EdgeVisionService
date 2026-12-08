// ============================================================
// T16 验收：媒体进程的三类控制命令（OSD 开关 / 变倍 / 录像开关）
//
// 覆盖两段**必须同时成立**的链路（任何一段退回旧写法都是"命令成功但没效果"）：
//   ① 协议层：media.json → 解码 → 校验 → 编译成 patch
//        · zoom.ratio（int 100…700 = 百分比）→ {"zoom":{"ratio":2.5}}
//        · record.enable / osd.enable（bool）→ {"enable":true}
//        · 越界 / 类型错 / 不该带 selector → kBadValue（且**不**产生 patch）
//        · 三种线格式（JSON / hex / 二进制 TLV）语义等价
//        · commands[].node 的节点归属（osd / vpss / record）
//   ② 节点层：patch 落到节点后行为真的变
//        · VpssNode::hot_apply_patch → hot_zoom_ratio() 变化；越界被拒且原值不变
//        · RecordNode::hot_set_enabled → wants_encoded_packet() 翻转
//          （这一条最关键：push 只在 wants_encoded_packet() 为真时发布编码包，
//           它不翻转 = 命令打开了录制却一段都录不到）
//
// 为什么不测"MQTT 收包 → 主循环 drain"整条：那需要 broker + 真实流水线，
// 由 run_t16_cmd.sh 的 E2E 段（mosquitto_pub）覆盖；这里跑的是纯 CPU 断言。
//
// 复用**同一份实现**（链接 comm_api + pipeline_api），不在测试里复制逻辑。
// 用法：./bin/test_cmd        （退出码 0 = 全过）
//       由 scripts/tests/run_t16_cmd.sh 调用；make test 会自动带上
// ============================================================
#include "cmd_protocol.h"
#include "media_protocol.h"
#include "module_record.h"
#include "module_vpss.h"
#include "protocol_spec.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace
{

int g_pass = 0;
int g_fail = 0;

void check(bool cond, const char *name)
{
  if (cond)
  {
    ++g_pass;
    std::printf("[PASS] %s\n", name);
  }
  else
  {
    ++g_fail;
    std::printf("[FAIL] %s\n", name);
  }
}

// 解一条 JSON 命令并编译成 patch；成功返回 true，patch 写进 *patch
bool BuildPatch(const std::string &json, evs::cmd::MediaCommand *mc, std::string *patch,
                evs::cmd::CmdError *code, std::string *err)
{
  evs::cmd::CmdError c = evs::cmd::CmdError::kOk;
  std::string e;
  if (!evs::cmd::Decode(evs::cmd::JsonWire{json}, mc, &c, &e))
  {
    if (code != NULL)
      *code = c;
    if (err != NULL)
      *err = e;
    return false;
  }
  return evs::cmd::MediaParamToPatch(*mc, patch, code, err);
}

// 组装一条 JSON 命令：{"v":1,"component":"media","action":…,"msg":{…}}
std::string Json(const std::string &action, const std::string &body)
{
  return std::string("{\"v\":1,\"component\":\"media\",\"action\":\"") + action +
         "\",\"msg\":{" + body + "}}";
}

// 二进制（BinWire）一条 zoom.ratio 命令：5 B 前缀 + TLV（tag 0x21 int32 LE）
std::string BinZoomRatio(uint16_t action, uint16_t channel, int32_t value)
{
  std::string b;
  b.push_back(static_cast<char>(1)); // component = media
  b.push_back(static_cast<char>(action & 0xFF));
  b.push_back(static_cast<char>((action >> 8) & 0xFF));
  b.push_back(static_cast<char>(channel & 0xFF));
  b.push_back(static_cast<char>((channel >> 8) & 0xFF));
  b.push_back(static_cast<char>(0x21)); // value.int32
  b.push_back(static_cast<char>(4));
  b.push_back(static_cast<char>(0));
  for (int i = 0; i < 4; ++i)
    b.push_back(static_cast<char>((static_cast<uint32_t>(value) >> (8 * i)) & 0xFF));
  return b;
}

} // namespace

int main()
{
  using namespace evs::cmd;

  std::printf("== 媒体进程控制命令（osd.enable / zoom.ratio / record.enable）断言 ==\n");

  // 协议表自检先跑一遍：表被手改过（漏项 / 重复 / 段外）时后面的断言都没意义
  {
    std::string err;
    check(ValidateMediaParamTable(&err), "A0 参数表自检通过（漏项 / 重复 / 段外全无）");
    check(ValidateMediaReportTable(&err), "A0b 上报表自检通过（与命令表无撞号）");
  }

  // ---------------- A. 变倍命令 zoom.ratio ----------------
  {
    MediaCommand mc;
    std::string patch;
    CmdError code = CmdError::kOk;
    std::string err;
    const bool ok = BuildPatch(Json("zoom.ratio", "\"channel\":0,\"value\":250"), &mc, &patch,
                               &code, &err);
    check(ok, "A1 zoom.ratio=250 解码 + 编译 patch 成功");
    check(mc.param == MediaParam::kZoomRatio, "A2 落到 kZoomRatio（0x0120）");
    check(patch == "{\"zoom\":{\"ratio\":2.5}}", "A3 patch = {\"zoom\":{\"ratio\":2.5}}");
    check(IsPatchParam(mc.param), "A4 zoom.ratio 是 patch 型（不是动作型）");
  }
  {
    MediaCommand mc;
    std::string patch;
    BuildPatch(Json("zoom.ratio", "\"value\":100"), &mc, &patch, NULL, NULL);
    check(patch == "{\"zoom\":{\"ratio\":1.0}}", "A5 value=100 → ratio=1.0（等于关闭）");
  }
  {
    MediaCommand mc;
    std::string patch;
    BuildPatch(Json("zoom.ratio", "\"value\":700"), &mc, &patch, NULL, NULL);
    check(patch == "{\"zoom\":{\"ratio\":7.0}}", "A6 value=700 → ratio=7.0（RGA 实测上限）");
  }
  {
    // 越界是控制面该拦的事：RGA 对 8× 直接拒单，放过去就是每帧 blit 失败
    MediaCommand mc;
    std::string patch;
    CmdError code = CmdError::kOk;
    std::string err;
    const bool ok = BuildPatch(Json("zoom.ratio", "\"value\":800"), &mc, &patch, &code, &err);
    check(!ok && code == CmdError::kBadValue,
          "A7 value=800 越界 → kBadValue（8× 会被驱动拒单）");
    check(!err.empty(), "A8 越界时 err 说明范围（回执直接用）");
  }
  {
    MediaCommand mc;
    std::string patch;
    CmdError code = CmdError::kOk;
    std::string err;
    const bool ok = BuildPatch(Json("zoom.ratio", "\"value\":99"), &mc, &patch, &code, &err);
    check(!ok && code == CmdError::kBadValue, "A9 value=99 越界（低于 1.0×）→ kBadValue");
  }
  {
    MediaCommand mc;
    std::string patch;
    CmdError code = CmdError::kOk;
    std::string err;
    const bool ok = BuildPatch(Json("zoom.ratio", "\"value\":true"), &mc, &patch, &code, &err);
    check(!ok && code == CmdError::kBadValue, "A10 value=true 类型错 → kBadValue");
  }
  {
    MediaCommand mc;
    std::string patch;
    CmdError code = CmdError::kOk;
    std::string err;
    const bool ok = BuildPatch(Json("zoom.ratio", "\"selector\":\"x\",\"value\":200"), &mc,
                               &patch, &code, &err);
    check(!ok && code == CmdError::kBadValue, "A11 zoom.ratio 不接受 selector（forbidden）");
  }
  {
    // 二进制侧必须与 JSON 等价（两种线格式同构是本协议的老规矩）
    MediaCommand mc;
    std::string patch;
    CmdError code = CmdError::kOk;
    std::string err;
    const std::string bytes = BinZoomRatio(0x0120, 0, 250);
    const bool ok =
        Decode(BinWire{reinterpret_cast<const uint8_t *>(bytes.data()), bytes.size()}, &mc,
               &code, &err);
    check(ok, "A12 二进制（TLV int32=250）解码成功");
    check(ok && MediaParamToPatch(mc, &patch, &code, &err) &&
              patch == "{\"zoom\":{\"ratio\":2.5}}",
          "A13 二进制与 JSON 编出**同一个** patch（2.5）");
  }

  // ---------------- B. 录像开关 record.enable ----------------
  {
    MediaCommand mc;
    std::string patch;
    CmdError code = CmdError::kOk;
    std::string err;
    const bool ok = BuildPatch(Json("record.enable", "\"channel\":0,\"value\":true"), &mc,
                               &patch, &code, &err);
    check(ok && mc.param == MediaParam::kRecordEnable, "B1 record.enable=true 解码成功（0x0130）");
    check(patch == "{\"enable\":true}", "B2 patch = {\"enable\":true}（top_enable 形状）");
  }
  {
    MediaCommand mc;
    std::string patch;
    BuildPatch(Json("record.enable", "\"value\":false"), &mc, &patch, NULL, NULL);
    check(patch == "{\"enable\":false}", "B3 record.enable=false → {\"enable\":false}");
  }
  {
    MediaCommand mc;
    std::string patch;
    CmdError code = CmdError::kOk;
    std::string err;
    const bool ok =
        BuildPatch(Json("record.enable", "\"value\":\"yes\""), &mc, &patch, &code, &err);
    check(!ok && code == CmdError::kBadValue, "B4 record.enable 必须是布尔（\"yes\" 被拒）");
  }

  // ---------------- C. OSD 开关（老命令，防回归）----------------
  {
    MediaCommand mc;
    std::string patch;
    CmdError code = CmdError::kOk;
    std::string err;
    const bool ok = BuildPatch(Json("osd.enable", "\"channel\":0,\"value\":false"), &mc,
                               &patch, &code, &err);
    check(ok && patch == "{\"enable\":false}", "C1 osd.enable=false → {\"enable\":false}");
    check(mc.param == MediaParam::kOsdEnable, "C2 osd.enable 仍是 0x0101（编号不漂）");
  }

  // ---------------- D. 节点归属（分发器据此选 collect_*）----------------
  {
    const ParamSpec *osd = FindMediaParam(0x0101);
    const ParamSpec *osd_el = FindMediaParam(0x0110);
    const ParamSpec *zoom = FindMediaParam(0x0120);
    const ParamSpec *rec = FindMediaParam(0x0130);
    check(osd != NULL && osd->node == NodeTarget::kOsd, "D1 osd.enable 落到 osd");
    check(osd_el != NULL && osd_el->node == NodeTarget::kOsd, "D2 osd.element.enable 落到 osd");
    check(zoom != NULL && zoom->node == NodeTarget::kVpss, "D3 zoom.ratio 落到 vpss");
    check(rec != NULL && rec->node == NodeTarget::kRecord, "D4 record.enable 落到 record");
    check(std::strcmp(ToString(NodeTarget::kVpss), "vpss") == 0, "D5 ToString(NodeTarget) = vpss");
    NodeTarget t = NodeTarget::kOsd;
    check(ParseNodeTarget("RECORD", &t) && t == NodeTarget::kRecord,
          "D6 ParseNodeTarget 不区分大小写");
  }
  {
    // 未分配的编号必须拒绝（0x0140 还没分给任何人）
    MediaCommand mc;
    std::string patch;
    CmdError code = CmdError::kOk;
    std::string err;
    const bool ok = BuildPatch(Json("0x0140", "\"value\":1"), &mc, &patch, &code, &err);
    check(!ok && code == CmdError::kUnknownCmd, "D7 未分配的 0x0140 → kUnknownCmd");
  }

  // ---------------- E. VpssNode 热更（patch → 期望值）----------------
  {
    VpssNode node;
    node.create(0, "vpss");
    node.set_data("{\"vpss\":{\"enable\":true,\"zoom\":{\"ratio\":1.0}}}");

    std::string err;
    check(node.hot_zoom_ratio() == 1.0, "E1 启动档 ratio=1.0（配置为起点）");
    check(node.hot_apply_patch("{\"zoom\":{\"ratio\":2.5}}", &err),
          "E2 hot_apply_patch({\"zoom\":{\"ratio\":2.5}}) 接受");
    check(node.hot_zoom_ratio() == 2.5, "E3 期望倍率变成 2.5（run 线程下一帧落地）");
    check(err.empty(), "E4 成功时 err 为空");

    check(node.hot_apply_patch("{\"zoom\":{\"ratio\":1.0}}", &err), "E5 关闭档 1.0 接受");
    check(node.hot_zoom_ratio() == 1.0, "E6 倍率回到 1.0");

    err.clear();
    check(!node.hot_apply_patch("{\"zoom\":{\"ratio\":8.0}}", &err) && !err.empty(),
          "E7 ratio=8.0 被拒（超 7× 上限）且 err 有原因");
    check(node.hot_zoom_ratio() == 1.0, "E8 被拒后期望值**一字未改**（仍是 1.0）");

    err.clear();
    check(!node.hot_apply_patch("{\"zoom\":{\"ratio\":2.0,\"cx\":1.5}}", &err) && !err.empty(),
          "E9 cx=1.5 越界被拒");
    err.clear();
    check(!node.hot_apply_patch("{\"enable\":true}", &err) && !err.empty(),
          "E10 整节点 enable 不进热更（改链路要改配置）");
    err.clear();
    check(!node.hot_apply_patch("not-json", &err) && !err.empty(), "E11 非法 JSON 被拒");
    check(node.hot_zoom_backend() != NULL,
          "E12 hot_zoom_backend() 可查（unknown/ready/unavailable）");
  }
  {
    // enable=false 的节点不该"假装成功"（变倍无处可落）
    VpssNode node;
    node.create(0, "vpss");
    node.set_data("{\"vpss\":{\"enable\":false}}");
    std::string err;
    check(!node.hot_set_zoom(2.0, 0.5, 0.5, &err) && !err.empty(),
          "E13 enable=false 的 vpss 拒变倍命令（err 指向配置项）");
  }

  // ---------------- F. RecordNode 热更（wants_encoded_packet 必须翻转）----------------
  {
    RecordNode node;
    node.create(0, "rec");
    node.set_data("{\"record\":{\"enable\":false,\"format\":\"fmp4\"}}");
    // ★ 注意 F1/F7 的期望值：enable=false **且参数集还没攒到**时，节点仍然索取码流
    //   —— 那是"参数集探针"（MPP 只在流启动时带 VPS/SPS/PPS，不提前攒就永远开不了段）。
    //   攒齐之后（param_ready_=true）才回到"关闭即零开销"。这条语义在
    //   module_record.h 的 wants_encoded_packet() 注释里，实测见 TESTLOG §5.89。
    check(node.wants_encoded_packet(),
          "F1 enable=false 但参数集未就绪 → 仍索取码流（探针，否则运行期开录必失败）");
    check(node.hot_set_enabled(true), "F2 hot_set_enabled(true) 接受");
    check(node.wants_encoded_packet(),
          "F3 打开后 wants_encoded_packet()=true（否则 push 不发布，录像录不到）");
    check(node.hot_enabled(), "F4 hot_enabled() 反映运行期状态");
    check(node.hot_set_enabled(true), "F5 重复下发同一条命令是幂等的（不报错）");
    check(node.hot_set_enabled(false), "F6 hot_set_enabled(false) 接受");
    check(!node.hot_enabled(), "F7 关闭后 hot_enabled()=false（录制线程据此收口当前段）");
  }
  {
    RecordNode node;
    node.create(0, "rec");
    node.set_data("{\"record\":{\"enable\":false,\"format\":\"nv12\"}}");
    std::string err;
    check(node.hot_apply_patch("{\"enable\":true}", &err), "F8 record.enable 走 patch 入口");
    check(!node.wants_encoded_packet(),
          "F9 format=nv12 时仍不索取编码包（它落的是原始帧，不是码流）");
    err.clear();
    check(!node.hot_apply_patch("{\"enable\":\"yes\"}", &err) && !err.empty(),
          "F10 patch 的 enable 必须是布尔");
    err.clear();
    check(!node.hot_apply_patch("{\"zoom\":{\"ratio\":2.0}}", &err) && !err.empty(),
          "F11 record 节点不认 zoom patch（错投要拒，别静默接受）");
  }

  // ---------------- 汇总 ----------------
  std::printf("----------------------------------------\n");
  std::printf("T16 结果：%d PASS / %d FAIL\n", g_pass, g_fail);
  return (g_fail == 0) ? 0 : 1;
}
