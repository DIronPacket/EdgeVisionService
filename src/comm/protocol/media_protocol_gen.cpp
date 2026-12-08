// ============================================================
// 本文件由脚本生成，**不要手改**
//   源文件：src/comm/protocol/media.json（sha256 28db772f26ec1631…）
// ============================================================

#include "media_protocol_gen.h"

#include <cstring>
#include <string>

namespace evs {
namespace cmd {

// 字段顺序必须与 protocol_spec.h 的 ParamSpec **完全一致**（POD 静态初始化）
const ParamSpec kMediaSpecs[] = {
  // osd.enable：整节点开关；不接受 selector（元素级开关用 osd.element.enable）（落到 osd）
  {0x0101, "osd.enable", "kOsdEnable", ValueType::kBool, SelPolicy::kForbidden, NULL, 0, 0, 0, PatchShape::kTopEnable, NULL, false, "整节点开关；不接受 selector（元素级开关用 osd.element.enable）", NodeTarget::kOsd},
  // osd.color：OSD 文字颜色；selector 缺省 = text（十字有专属命令）（落到 osd）
  {0x0102, "osd.color", "kOsdColor", ValueType::kColor, SelPolicy::kDefault, "text", 0, 0, 0, PatchShape::kElement, "color", false, "OSD 文字颜色；selector 缺省 = text（十字有专属命令）", NodeTarget::kOsd},
  // osd.crosshair.enable：十字光标开关；selector 缺省 = crosshair（该通道全部十字）（落到 osd）
  {0x0103, "osd.crosshair.enable", "kCrosshairEnable", ValueType::kBool, SelPolicy::kDefault, "crosshair", 0, 0, 0, PatchShape::kElement, "enable", false, "十字光标开关；selector 缺省 = crosshair（该通道全部十字）", NodeTarget::kOsd},
  // osd.crosshair.color：十字光标颜色；selector 缺省 = crosshair（落到 osd）
  {0x0104, "osd.crosshair.color", "kCrosshairColor", ValueType::kColor, SelPolicy::kDefault, "crosshair", 0, 0, 0, PatchShape::kElement, "color", false, "十字光标颜色；selector 缺省 = crosshair", NodeTarget::kOsd},
  // osd.crosshair.size：十字光标单侧臂长（总跨度 2N+1）；与 osd_params.cpp 的 kMaxCrosshairSize 对齐（落到 osd）
  {0x0105, "osd.crosshair.size", "kCrosshairSize", ValueType::kInt, SelPolicy::kDefault, "crosshair", 1, 4096, 0, PatchShape::kElement, "size", false, "十字光标单侧臂长（总跨度 2N+1）；与 osd_params.cpp 的 kMaxCrosshairSize 对齐", NodeTarget::kOsd},
  // osd.element.enable：任意元素开关，selector 必填（元素 id 或类型名）（落到 osd）
  {0x0110, "osd.element.enable", "kOsdElementEnable", ValueType::kBool, SelPolicy::kRequired, NULL, 0, 0, 0, PatchShape::kElement, "enable", false, "任意元素开关，selector 必填（元素 id 或类型名）", NodeTarget::kOsd},
  // osd.element.color：任意元素颜色，selector 必填（落到 osd）
  {0x0111, "osd.element.color", "kOsdElementColor", ValueType::kColor, SelPolicy::kRequired, NULL, 0, 0, 0, PatchShape::kElement, "color", false, "任意元素颜色，selector 必填", NodeTarget::kOsd},
  // osd.element.size：任意元素尺寸，selector 必填；配置里只有 crosshair 认 size，其它类型静默忽略（落到 osd）
  {0x0112, "osd.element.size", "kOsdElementSize", ValueType::kInt, SelPolicy::kRequired, NULL, 1, 4096, 0, PatchShape::kElement, "size", false, "任意元素尺寸，selector 必填；配置里只有 crosshair 认 size，其它类型静默忽略", NodeTarget::kOsd},
  // osd.patch：逃生口：直接给完整 patch JSON（走 hot_apply_patch，原样透出）（落到 osd）
  {0x011F, "osd.patch", "kOsdPatch", ValueType::kText, SelPolicy::kForbidden, NULL, 0, 0, 4096, PatchShape::kRaw, NULL, false, "逃生口：直接给完整 patch JSON（走 hot_apply_patch，原样透出）", NodeTarget::kOsd},
  // zoom.ratio：电子变倍倍数，**百分比整数**：100 = 1.00×（关），250 = 2.50×，上限 700 = 7.00×（8× 被 RGA 驱动拒单）；落到 VpssNode::hot_set_zoom，运行期生效、不落盘（落到 vpss）
  {0x0120, "zoom.ratio", "kZoomRatio", ValueType::kInt, SelPolicy::kForbidden, NULL, 100, 700, 0, PatchShape::kZoom, "ratio", false, "电子变倍倍数，**百分比整数**：100 = 1.00×（关），250 = 2.50×，上限 700 = 7.00×（8× 被 RGA 驱动拒单）；落到 VpssNode::hot_set_zoom，运行期生效、不落盘", NodeTarget::kVpss},
  // record.enable：录像开关：true = 开始录（下个 IDR 起开新段），false = 收口当前段后停；落到 RecordNode::hot_set_enabled，运行期生效、不落盘（落到 record）
  {0x0130, "record.enable", "kRecordEnable", ValueType::kBool, SelPolicy::kForbidden, NULL, 0, 0, 0, PatchShape::kTopEnable, NULL, false, "录像开关：true = 开始录（下个 IDR 起开新段），false = 收口当前段后停；落到 RecordNode::hot_set_enabled，运行期生效、不落盘", NodeTarget::kRecord},
  // osd.query：查询当前参数（动作型）；回执默认不放 hot_dump()，易超 4 KB（落到 osd）
  {0x0180, "osd.query", "kOsdQuery", ValueType::kNone, SelPolicy::kForbidden, NULL, 0, 0, 0, PatchShape::kNone, NULL, true, "查询当前参数（动作型）；回执默认不放 hot_dump()，易超 4 KB", NodeTarget::kOsd},
  // osd.save：立刻回写 config/osd.json（动作型，调 hot_save_now）（落到 osd）
  {0x0181, "osd.save", "kOsdSave", ValueType::kNone, SelPolicy::kForbidden, NULL, 0, 0, 0, PatchShape::kNone, NULL, true, "立刻回写 config/osd.json（动作型，调 hot_save_now）", NodeTarget::kOsd},
};

const size_t kMediaSpecsCount = sizeof(kMediaSpecs) / sizeof(kMediaSpecs[0]);

const char *ToString(MediaParam p)
{
  const ParamSpec *s = FindMediaParam(static_cast<uint16_t>(p));
  return (s != NULL) ? s->name : "unknown";
}

bool ParseMediaParam(const char *text, MediaParam *out)
{
  if (out == NULL || text == NULL || text[0] == '\0')
    return false;
  // 先按助记符查（不区分大小写）
  {
    const ParamSpec *s = FindSpecByName(kMediaSpecs, kMediaSpecsCount, text);
    if (s != NULL)
    {
      *out = static_cast<MediaParam>(s->cmd);
      return true;
    }
  }
  // 再按编号查（十进制或 0x 前缀），与 JSON 里 cmd 写数字的口径一致
  {
    const bool hex = (text[0] == '0' && (text[1] == 'x' || text[1] == 'X'));
    const char *p = hex ? text + 2 : text;
    if (*p == '\0')
      return false;
    uint32_t v = 0;
    for (; *p != '\0'; ++p)
    {
      uint32_t d;
      if (*p >= '0' && *p <= '9')
        d = static_cast<uint32_t>(*p - '0');
      else if (hex && *p >= 'a' && *p <= 'f')
        d = static_cast<uint32_t>(*p - 'a' + 10);
      else if (hex && *p >= 'A' && *p <= 'F')
        d = static_cast<uint32_t>(*p - 'A' + 10);
      else
        return false;
      v = v * (hex ? 16u : 10u) + d;
      if (v > 0xFFFFu)
        return false;
    }
    const ParamSpec *s = FindMediaParam(static_cast<uint16_t>(v));
    if (s == NULL)
      return false;
    *out = static_cast<MediaParam>(v);
    return true;
  }
}

const ParamSpec *FindMediaParam(uint16_t cmd)
{
  return FindSpec(kMediaSpecs, kMediaSpecsCount, cmd);
}

bool ValidateMediaParamTable(std::string *err)
{
  if (!ValidateSpecTable(kMediaSpecs, kMediaSpecsCount, err))
    return false;
  // 表项数必须等于生成时 json 里的命令数（防手改生成物造成漏项/多项）
  const size_t kDeclared = 13;
  if (kMediaSpecsCount != kDeclared)
  {
    if (err != NULL)
      *err = "表项数 " + std::to_string(kMediaSpecsCount) +
             " 与枚举声明的 " + std::to_string(kDeclared) +
             " 不一致（生成物被手改过？）";
    return false;
  }
  return true;
}

// ---- 上报表（上行 report）：与命令表同构，多出 topic 后缀 + qos/retain ----

// 字段顺序必须与 protocol_spec.h 的 ReportSpec **完全一致**（POD 静态初始化）
const ReportSpec kMediaReports[] = {
  // report.started：流启动完成；带原因码与耗时
  {0x01A0, "report.started", "kReportStarted", "started", 1, false, "流启动完成；带原因码与耗时"},
  // report.stopped：流已停止（正常或按命令）
  {0x01A1, "report.stopped", "kReportStopped", "stopped", 1, false, "流已停止（正常或按命令）"},
  // report.error：运行期错误；带原因码（采集 / 编码 / 推流哪一层失败）
  {0x01A2, "report.error", "kReportError", "error", 1, false, "运行期错误；带原因码（采集 / 编码 / 推流哪一层失败）"},
  // report.heartbeat：1 Hz 在线心跳；retain=1 让云端一连上就知在线（丢了不影响业务，所以 QoS0）
  {0x01A3, "report.heartbeat", "kReportHeartbeat", "heartbeat", 0, true, "1 Hz 在线心跳；retain=1 让云端一连上就知在线（丢了不影响业务，所以 QoS0）"},
  // report.stats：1 Hz 聚合统计：fps / 码率 / 丢帧 / 编码耗时
  {0x01A4, "report.stats", "kReportStats", "stats", 0, false, "1 Hz 聚合统计：fps / 码率 / 丢帧 / 编码耗时"},
  // report.offline：遗嘱（LWT）：连接异常断开时由 broker 代发，所以 retain=1 且本进程不发
  {0x01A5, "report.offline", "kReportOffline", "offline", 1, true, "遗嘱（LWT）：连接异常断开时由 broker 代发，所以 retain=1 且本进程不发"},
  // report.detect：AI 检测结果（module_ai）：ch / w·h（源分辨率，boxes 的坐标系）/ frame_ts / infer_ms / dropped / boxes[{cls,score,x,y,w,h}]
  {0x01A6, "report.detect", "kReportDetect", "detect", 0, false, "AI 检测结果（module_ai）：ch / w·h（源分辨率，boxes 的坐标系）/ frame_ts / infer_ms / dropped / boxes[{cls,score,x,y,w,h}]"},
};

const size_t kMediaReportsCount = sizeof(kMediaReports) / sizeof(kMediaReports[0]);

const ReportSpec *FindMediaReport(uint16_t id)
{
  return FindReport(kMediaReports, kMediaReportsCount, id);
}

const char *MediaReportTopic(uint16_t id)
{
  // 完整主题在这里拼好（不在运行期拼字符串：无堆分配、可当常量用）
  switch (id)
  {
  case 0x01A0: // report.started
    return "evs/v1/media/report/started";
  case 0x01A1: // report.stopped
    return "evs/v1/media/report/stopped";
  case 0x01A2: // report.error
    return "evs/v1/media/report/error";
  case 0x01A3: // report.heartbeat
    return "evs/v1/media/report/heartbeat";
  case 0x01A4: // report.stats
    return "evs/v1/media/report/stats";
  case 0x01A5: // report.offline
    return "evs/v1/media/report/offline";
  case 0x01A6: // report.detect
    return "evs/v1/media/report/detect";
  default:
    return NULL;
  }
}

const char *ToString(MediaReport e)
{
  const ReportSpec *s = FindMediaReport(static_cast<uint16_t>(e));
  return (s != NULL) ? s->name : "unknown";
}

bool ParseMediaReport(const char *text, MediaReport *out)
{
  if (out == NULL || text == NULL || text[0] == '\0')
    return false;
  // 先按助记符查（不区分大小写）
  {
    const ReportSpec *s = FindReportByName(kMediaReports, kMediaReportsCount, text);
    if (s != NULL)
    {
      *out = static_cast<MediaReport>(s->id);
      return true;
    }
  }
  // 再按编号查（十进制或 0x 前缀），与 JSON 里 action 写数字的口径一致
  {
    const bool hex = (text[0] == '0' && (text[1] == 'x' || text[1] == 'X'));
    const char *p = hex ? text + 2 : text;
    if (*p == '\0')
      return false;
    uint32_t v = 0;
    for (; *p != '\0'; ++p)
    {
      uint32_t d;
      if (*p >= '0' && *p <= '9')
        d = static_cast<uint32_t>(*p - '0');
      else if (hex && *p >= 'a' && *p <= 'f')
        d = static_cast<uint32_t>(*p - 'a' + 10);
      else if (hex && *p >= 'A' && *p <= 'F')
        d = static_cast<uint32_t>(*p - 'A' + 10);
      else
        return false;
      v = v * (hex ? 16u : 10u) + d;
      if (v > 0xFFFFu)
        return false;
    }
    const ReportSpec *s = FindMediaReport(static_cast<uint16_t>(v));
    if (s == NULL)
      return false;
    *out = static_cast<MediaReport>(v);
    return true;
  }
}

bool ValidateMediaReportTable(std::string *err)
{
  if (!ValidateReportTable(kMediaReports, kMediaReportsCount, err))
    return false;
  // 表项数必须等于生成时 json 里的上报条数（防手改生成物造成漏项/多项）
  const size_t kDeclared = 7;
  if (kMediaReportsCount != kDeclared)
  {
    if (err != NULL)
      *err = "上报表项数 " + std::to_string(kMediaReportsCount) +
             " 与生成时声明的 " + std::to_string(kDeclared) +
             " 不一致（生成物被手改过？）";
    return false;
  }
  // ★ 跨表撞号：上报与命令共用 Envelope.action 的编号空间，运行期两张表看不到对方
  for (size_t i = 0; i < kMediaReportsCount; ++i)
  {
    if (FindSpec(kMediaSpecs, kMediaSpecsCount, kMediaReports[i].id) != NULL)
    {
      if (err != NULL)
        *err = std::string("上报 ") + kMediaReports[i].name +
               " 的编号与命令表撞号（两者共用 action 编号空间）";
      return false;
    }
  }
  return true;
}

// ---- 方向 → 消息表 ----
const DirectionSpec kMediaDirections[] = {
  {"cmd", "commands"}, // cmd 方向 → commands 表
  {"rpy", "replies"}, // reply 方向 → replies 表
  {"report", "reports"}, // report 方向 → reports 表
};

const size_t kMediaDirectionsCount = sizeof(kMediaDirections) / sizeof(kMediaDirections[0]);

const DirectionSpec *FindMediaDirection(const char *segment)
{
  if (segment == NULL)
    return NULL;
  for (size_t i = 0; i < kMediaDirectionsCount; ++i)
  {
    if (std::strcmp(kMediaDirections[i].segment, segment) == 0)
      return &kMediaDirections[i];
  }
  return NULL;
}

} // namespace cmd
} // namespace evs
