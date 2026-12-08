#ifndef EVS_COMM_PROTOCOL_MEDIA_PROTOCOL_H
#define EVS_COMM_PROTOCOL_MEDIA_PROTOCOL_H

// ============================================================
// 媒体进程（图像处理）命令协议 —— 编号段 0x01xx
//
// 接收方：evs_media 里**三类节点**（由 media.json 的 commands[].node 指定）：
//   0x01xx 的 osd.*      → OsdNode   （每通道一个：osd0 / osd1 …）
//   0x0120 的 zoom.*     → VpssNode  （每通道一个：vpss0 / vpss1 …）
//   0x0130 的 record.*   → RecordNode（每通道一个：rec0 / rec1 …）
// 落地方式：本文件只做「解码 + 校验 + 编译成 patch」，**不 include 任何 pipeline
//   头文件**（comm 库不能反向依赖流水线）。媒体进程的分发器拿到 MediaCommand /
//   patch JSON 后按 NodeTarget 调对应节点的 hot_* 入口，链路见
//   src/comm/protocol/README.md §5。
//
//   命令                       → 节点入口
//   kOsdEnable                 → OsdNode::hot_apply_patch({"enable":true})  ≡ hot_set_enabled
//   kOsdColor                  → OsdNode::hot_apply_patch({"elements":[{"select":…,"color":"#RRGGBB"}]})
//   kCrosshairEnable           → OsdNode::hot_set_element_enabled("crosshair", on)  ≡ 同形状 patch
//   kCrosshairColor            → OsdNode::hot_set_element_color("crosshair", "#RRGGBB")
//   kCrosshairSize             → OsdNode::hot_apply_patch({"elements":[{"select":…,"size":N}]})
//   kZoomRatio                 → VpssNode::hot_apply_patch({"zoom":{"ratio":2.5}})
//                                ≡ hot_set_zoom(2.5, cx, cy)（值 100…700 = 1.00×…7.00×）
//   kRecordEnable              → RecordNode::hot_apply_patch({"enable":true}) ≡ hot_set_enabled
//   kOsdQuery                  → OsdNode::hot_dump()（不是 patch，见 IsPatchParam）
//   kOsdSave                   → OsdNode::hot_save_now()
//
// ★ 为什么变倍倍率走**百分比整数**而不是浮点：wire 上的 ValueType 只有
//   none / bool / int / color / text 四种值（二进制 TLV 也只有对应的 5 个 tag），
//   加浮点要给三种线格式各加一个 tag 与一份校验 —— 而倍率本来就只有两位有效
//   小数（1.00…7.00）。所以线上传 250，patch 里再换成 2.5（唯一的换算点在本
//   文件的 MediaParamToPatch，不在节点里）。
//
// ★ selector（元素寻址）的归一化规则，实现在 DecodeMediaCommand 里：
//   · kOsdEnable            ：必须为空（元素级开关用 kOsdElementEnable）
//   · kOsdColor             ：空 → "text"（OSD 文字颜色；十字有专属命令）
//   · kCrosshairEnable/Color/Size：空 → "crosshair"（该通道全部十字）；非空 → 原样
//   · kOsdElementEnable/Color/Size：**必填**（空 → kBadValue）
//   · kOsdPatch / kOsdQuery / kOsdSave：必须为空
//
// ★ 为什么没有"改全部元素颜色"：OsdParams::FindElements 要求 select 至少给
//   id / type / index 之一（没有 select-all），协议层也不该去猜当前有哪些元素。
//   真要整屏换色，请逐类下发（text / box / crosshair / track / pip 各一条），
//   或在下一轮给 OsdParams 加一个 select.all —— 那是 OSD 侧的改动，不在本文件。
//
// ★ selector 与 OsdParams::SelectorToJson 的口径差异（已知，可接受）：
//   协议层规则更简单 —— selector 等于五类类型名之一（text/box/crosshair/track/pip）
//   就按"类型"寻址，否则按"id"寻址；而 OsdParams 是"显式 id 优先"。
//   只有在"用户给元素起的显式 id 恰好等于某个类型名"时两者才会不同。
// ============================================================

#include "media_protocol_gen.h" // MediaParam 枚举 + 参数表 + 上限常量（由 media.json 生成）

#include <cstdint>
#include <string>

namespace evs {
namespace cmd {

// 取值范围。**必须与 osd_params.cpp 的 kMaxCrosshairSize / kMaxThickness 保持一致**
// （那里是配置解析的唯一真源，这里是控制面提前拦截的口径；两边都改）。
// ★ media.json 里 kCrosshairSize / kOsdElementSize 的 value.min/max 是同一组数字，
//   改这里必须同步改 json 并重新生成（否则两个入口的拦截口径会分叉）。
const int kCrosshairSizeMin = 1;
const int kCrosshairSizeMax = 4096; // = osd_params.cpp 的 kMaxCrosshairSize

// 解码后的一条媒体命令（selector 已按上面的规则归一化）。
struct MediaCommand
{
  uint16_t channel = 0;  // 0 / 1 …；kChannelAll = 所有 osd 节点
  MediaParam param = MediaParam::kNone;
  std::string selector;  // 元素寻址（已归一化；动作型命令为空）
  CmdValue value;
};

// ---- 三个解码入口（与 cmd_protocol 的 Decode 同名重载，靠第 2 个参数类型区分）----
//   Decode(JsonWire, &mc, …)  MQTT JSON
//   Decode(BinWire,  &mc, …)  UDP 二进制（TLV）
//   Decode(HexWire,  &mc, …)  十六进制文本（调试/上位机；内部换字节后走 BinWire）
//
// 三者都是「cmd::Decode(wire, &msg) → DecodeMediaCommand(msg, …)」，
// **参数级校验只写一次**（DecodeMediaCommand），与线格式无关。
bool Decode(const JsonWire &w, MediaCommand *out, CmdError *code, std::string *err);
bool Decode(const HexWire &w, MediaCommand *out, CmdError *code, std::string *err);
bool Decode(const BinWire &w, MediaCommand *out, CmdError *code, std::string *err);

// 信封 + 参数级校验（三个入口共用，也是程序化调用的入口）。
// 成功填 out 并返回 true；失败写 code（kBadTarget / kUnknownCmd / kBadValue …）与
// err（带字段路径，形如 "value: osd.crosshair.size 必须是整数（当前 bool）"）。
bool DecodeMediaCommand(const CmdMessage &msg, MediaCommand *out, CmdError *code,
                        std::string *err);

// 这个参数是不是"能编译成 patch"的（false = kOsdQuery / kOsdSave 由分发器直接处理）。
bool IsPatchParam(MediaParam p);

// MediaCommand → OsdNode::hot_apply_patch 接受的 patch JSON。
//   kOsdEnable        → {"enable":true}
//   kOsdColor         → {"elements":[{"select":{"type":"text"},"color":"#RRGGBB"}]}
//   kCrosshairEnable  → {"elements":[{"select":{"type":"crosshair"},"enable":false}]}
//   kCrosshairColor   → {"elements":[{"select":{"type":"crosshair"},"color":"#FF0000"}]}
//   kCrosshairSize    → {"elements":[{"select":{"type":"crosshair"},"size":60}]}
//   kOsdPatch         → 原样透出（但会先校验它确实是一个 JSON 对象）
// 非 patch 型返回 false 且 code=kRejected（err 说明"该命令由分发器直接调用 hot_dump/
// hot_save_now"）——这是**契约**，不是错误路径。
bool MediaParamToPatch(const MediaCommand &cmd, std::string *patch_json, CmdError *code,
                       std::string *err);

} // namespace cmd
} // namespace evs

#endif // EVS_COMM_PROTOCOL_MEDIA_PROTOCOL_H
