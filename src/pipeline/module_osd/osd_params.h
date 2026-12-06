#ifndef OSD_PARAMS_H
#define OSD_PARAMS_H

// ============================================================
// OsdParams —— 叠加节点的「参数对象」（唯一真源）
//
// 为什么单独一层：S1~S5 的实现把参数直接编进节点成员（set_data 一次编译，
// 运行期只读）。要支持「运行期改参数」（关掉 OSD / 单独关十字 / 换颜色 …）
// 就必须回答三个问题，本文件就是这三个答案：
//
//   ① 谁可以被外部改？   —— 只有这里。节点（OsdNode）只从 snapshot() 读，
//                          外部（未来的通信指令入口）只通过 Set*/ApplyPatch 写。
//   ② 改动怎么和绘制线程共存？
//                        —— 写时复制（COW）：写路径在锁内「拷一份 → 改 → 用同一套
//                          ParseOsdSegment 校验 → 原子替换 shared_ptr」；读路径锁内
//                          只拷一个 shared_ptr。绘制线程每帧看到的是**完整一致**的
//                          一份配置，永远不会看到"改了一半的 elements"。
//                          校验失败 → 旧参数原样保留（拒绝半生效）。
//   ③ 关机后怎么留下？    —— Persist()：把 raw_（与 osd.json 里的段同构、
//                          连 _comment 都在）原子写回 `_include_file` 指的那个文件
//                          的 `_include_key` 段（tmp + fsync 文件 + rename + fsync 目录）。
//                          raw_ 是「文件内容的镜像」，所以回写不会把用户手写的
//                          紧凑写法 / 注释 / 字段顺序换成一套规范化输出。
//
// 三层数据：
//   raw_      : json，段级原样（含 _comment、_include_file/_include_key 元信息）
//   snapshot_ : shared_ptr<const OsdConfig>，raw_ 编译后的只读快照
//   include_* : 回写目标（由 NodeConfigManager::ExpandInclude 注入）
//
// 线程安全：所有 public 方法可被任意线程并发调用（内部一把互斥锁）。
// ============================================================

#include "frame_buffer.h"       // 与 module_osd.h 的包含顺序保持一致
#include "preprocess_define.h"  // pre::Rect / pre::YuvColor

#include <json.hpp>

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

using json = nlohmann::json;

// 叠加元素类型（配置里的 "type" 字段）
enum class OsdElementType
{
  TEXT = 0,      // "text"
  BOX = 1,       // "box"
  CROSSHAIR = 2, // "crosshair"
  TRACK = 3,     // "track"
  PIP = 4,       // "pip"
  AI = 5         // "ai"（M2-2 动态检测框：读块上 "ai" 槽位，框 + 标签由 AI 结果驱动）
};

// 一个叠加元素。字段按类型分组，只有该类型用到的字段会被读：
//   TEXT      : rect.x/y、text、color、alpha、scale、draw_bg/bg_color/bg_alpha、padding
//   BOX       : rect、color、alpha、thickness、filled
//   CROSSHAIR : rect.x/y、size、color、alpha、thickness
//   TRACK     : rect、label(=text)、color、alpha、thickness、filled、文字相关字段
//   PIP       : src_rect、dst_rect、border_thickness、border_color
//   AI        : color、alpha、thickness、filled、label_mode、max_labels、文字相关字段
//               （框的位置/宽高来自块上 "ai" 槽位的检测结果，配置里不写 rect）
struct OsdElement
{
  OsdElementType type = OsdElementType::TEXT;
  bool enable = true;

  // 稳定标识：热更的寻址口径（"关闭十字" = 按 type 选中唯一命中，或按 id 精确命中）。
  //   显式配置 "id" → 用它；未配置 → 解析期自动生成 "<type>#<数组下标>"（如 "crosshair#1"）。
  //   为什么要自动 id：下标会随配置增删漂移，而自动 id 至少在当前参数对象内唯一且可推理。
  std::string id;
  bool id_explicit = false; // 回写时只写用户显式给过的 id（不把自动 id 写进配置文件）

  // 通用几何：(x,y) 对 TEXT 是左上角、对 CROSSHAIR 是中心、对 BOX/TRACK 是矩形左上角
  pre::Rect rect;
  pre::YuvColor color;          // 前景色（默认白，已按 BT.601 转成 YUV）
  uint8_t alpha = 255;          // 整体不透明度：255 = 不透明（走快速覆盖路径）
  int thickness = 2;            // 边框线宽（像素）
  bool filled = false;          // true = 实心块（隐私遮挡 / 半透明遮罩）

  // TEXT / TRACK
  std::string text;             // TEXT: 文本内容；TRACK: 标签（空串 = 不画标签）
  int scale = 1;                // 整数字形放大倍数（点阵字最近邻）
  pre::YuvColor bg_color = pre::YuvColor(16, 128, 128); // 文字底块颜色（默认黑）
  uint8_t bg_alpha = 255;       // 底块不透明度（128 ≈ 半透明黑，暗背景下更好读）
  bool draw_bg = false;         // 是否铺底块
  int padding = 4;              // 底块 / 标签外扩像素

  // CROSSHAIR
  int size = 40;                // 单侧臂长（像素）：总跨度 = 2*size+1

  // AI（M2-2）：框来自块上 "ai" 槽位的 AiResult，配置只管"怎么画"
  int label_mode = 2;           // 标签内容：0=none 1=类名 2=类名+置信度 3=置信度
  int max_labels = 10;          // 最多给前 N 个框画标签（框本身全部画）

  // PIP
  pre::Rect src_rect;           // 源帧内的裁剪区域
  pre::Rect dst_rect;           // 目标帧内的落位（宽高必须与 src_rect 相同 = 1:1）
  int border_thickness = 0;     // 0 = 不画边框
  pre::YuvColor border_color;   // 边框颜色（默认白）
};

// 字体配置
struct OsdFontCfg
{
  std::string path;             // ttf/otf 路径；空 = 不加载矢量字
  int size = 24;                // 字号（像素）
  std::string bitmap_path;      // .evsfont 点阵字路径；空 = 不加载

  // 热更时要判断"字号/字体换了没"：只有换了才重开字体（见 OsdNode::maybe_reload_font）
  bool operator==(const OsdFontCfg &o) const
  {
    return path == o.path && size == o.size && bitmap_path == o.bitmap_path;
  }
  bool operator!=(const OsdFontCfg &o) const { return !(*this == o); }
};

// 引擎配置
struct OsdEngineCfg
{
  // 预留：当前实现里「不透明 = 直接覆盖、半透明 = YUV 线性混合」都由 CPU 做，
  // 这个开关用于日后把半透明合成切给 RGA（需要预乘 alpha 的 RGBA 中间层）。
  // "auto" = 按元素特性自动选（现等价于 "cpu"），"cpu" / "rga" 为强制指定。
  std::string blend = "auto";
  bool rga_pip = true;          // 允许 PiP 走 RGA（false = 用 CPU 通用搬移）
};

// 解析后的完整配置（= 一份不可变快照，热更时整份替换）
struct OsdConfig
{
  bool enable = false;          // 默认关：不加 osd 段时链路行为不变
  std::string src_slot = "nv12";
  OsdFontCfg font;
  OsdEngineCfg engine;
  std::vector<OsdElement> elements; // 含 enable=false 的（绘制时跳过，便于"再打开"）

  // 生效元素个数（enable=true）
  size_t active_count() const
  {
    size_t n = 0;
    for (size_t i = 0; i < elements.size(); ++i)
      if (elements[i].enable)
        ++n;
    return n;
  }

  // 有没有生效的 AI 元素（需要从块上读 "ai" 槽位）。
  //   run() 用它决定"要不要去查槽位"：没有 ai 元素时连 data("ai") 都不调，
  //   保持"不配 AI 元素 = 与接本节点前完全一致"（零额外锁）。
  //   只看 enable=true 的元素：关掉的 AI 元素不该让节点去读槽位。
  bool needs_ai() const
  {
    for (size_t i = 0; i < elements.size(); ++i)
      if (elements[i].enable && elements[i].type == OsdElementType::AI)
        return true;
    return false;
  }
};

// 元素类型名（配置里的字符串），日志 / 选择器 / 自动 id 都用它
const char *OsdElementTypeName(OsdElementType t);

// ==========================================
// 解析 + 校验（纯函数：不碰硬件、不起线程、不读写文件）
// ==========================================

// 段级解析：seg 就是 osd 段的内容（{"enable":..,"font":..,"engine":..,"elements":[..]}）。
// 失败时 err 形如 "elements[2].rect: 宽必须 > 0（当前 0）"。
bool ParseOsdSegment(const json &seg, OsdConfig &out, std::string &err);

// 带外壳的版本：config_str 形如 {"osd": {...}}（与 set_data 的入参一致）
bool ParseOsdConfigString(const std::string &config_str, OsdConfig &out, std::string &err);

// ==========================================
// 参数对象
// ==========================================
class OsdParams
{
public:
  OsdParams();

  // ---- 装载（set_data 调用一次）----
  // 成功 = raw_ / snapshot_ / include_* 全部就绪；失败 = 保持「未装配」状态（节点透传）。
  bool Load(const std::string &config_str, std::string &err);

  // ---- 读（run 线程每帧一次；锁内只拷 shared_ptr，O(1)）----
  std::shared_ptr<const OsdConfig> snapshot() const;

  // ---- 写（外部指令入口；线程安全）----
  // 统一走 patch：{"enable":..,"src_slot":..,"font":{..},"engine":{..},"elements":[..]}，
  // 语义见 README §11。校验失败 → 返回 false 且**参数对象一字未改**。
  bool ApplyPatch(const std::string &patch_json, std::string &err);

  // 便捷封装（通信层最常用的三条，等价于上面 patch 的一种写法）
  bool SetEnabled(bool on, std::string &err);
  // selector：元素 id（显式或自动）或类型名（该类型必须唯一命中）
  bool SetElementEnabled(const std::string &selector, bool on, std::string &err);
  // field：改哪个颜色字段（color / bg_color / border_color），默认 color
  bool SetElementColor(const std::string &selector, const std::string &rgb, std::string &err,
                       const std::string &field = "color");

  // ---- 回执 / 诊断 ----
  std::string Dump() const;          // 当前参数的 JSON（去掉 _include_* 元信息）
  bool dirty() const;                // 自 Load / 上次 Persist 之后被改过？
  std::string include_file() const;  // 回写目标文件（空 = 内联配置，无法回写）
  std::string include_key() const;   // 回写目标段（"channels/0" / "general" / "" = 整个文件）
  std::string last_error() const;
  uint64_t generation() const;       // 每次成功提交 +1（排障用）

  // ---- 落盘（stop() 时自动调；也可显式调）----
  // 只在 dirty() 时真写；没改过就什么都不碰（不重排格式、不动 mtime）。
  bool Persist(std::string &err);

private:
  // 找元素：sel 形如 {"id":"center"} / {"type":"crosshair"} / {"index":1}（可组合）
  bool FindElements(const json &sel, std::vector<size_t> &hits, std::string &err) const;
  // selector 字符串 → sel 对象（已加载的自动 id 优先，其次当类型名）
  bool SelectorToJson(const std::string &selector, json &sel, std::string &err) const;
  // 把 raw_copy 编译成新快照并原子替换（调用方持锁；失败不动任何状态）
  bool Commit(const json &raw_copy, std::string &err);
  // 由 raw 里的元素算「生效 id」（显式 id 优先，否则 <type>#<下标>）
  static std::string ElementIdAt(const json &elements, size_t idx);

private:
  mutable std::mutex mtx_;
  json raw_;                                     // 段级原样 JSON（含 _comment / 元信息）
  std::shared_ptr<const OsdConfig> snapshot_;     // 编译快照（COW 替换）
  std::string include_file_;                      // _include_file（绝对路径优先）
  std::string include_key_;                       // _include_key
  std::string last_error_;
  bool loaded_ = false;
  bool dirty_ = false;
  uint64_t gen_ = 0;                              // 每次成功提交 +1
};

// ==========================================
// 落盘工具（供 OsdParams 与测试共用；失败一律用 err 描述原因，不抛异常）
// ==========================================
// 原子写：先写 "<path>.tmp" + fsync，再 rename 覆盖，最后 fsync 目录。
// 掉电时要么是旧文件、要么是新文件，不会出现半截 JSON。
bool WriteFileAtomic(const std::string &path, const std::string &data, std::string &err);
bool ReadWholeFile(const std::string &path, std::string &out);

#endif // OSD_PARAMS_H

