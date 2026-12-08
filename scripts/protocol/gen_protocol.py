#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""从 <component>.json 生成协议文件（枚举 + 参数表）。

用法（从仓库任意位置执行均可，脚本自己定位仓库根）：
    python3 scripts/protocol/gen_protocol.py --in src/comm/protocol/media.json
    python3 scripts/protocol/gen_protocol.py --in src/comm/protocol/media.json --check
    python3 scripts/protocol/gen_protocol.py --in src/comm/protocol/media.json --emit-md

设计要点（2026-12-03）：
  1. **生成物入库，构建不依赖 python**：CMake 不调本脚本；改完 json 手动跑一次，
     生成物与 json 一起提交。板端/交叉编译环境不需要 python3。
  2. `--check` 给 CI/测试用：重新生成到内存与仓库文件比对，不一致就退出码 1
     （防"改了 json 忘了重新生成"）。
  3. 所有校验都在本脚本做一遍（一次列全所有问题），生成物里另有运行期
     ValidateSpecTable() 再查一遍（防手改生成物）。

只依赖 Python 3 标准库，不引入任何第三方包（与仓库"零新依赖"硬约束一致）。
"""

import argparse
import hashlib
import json
import os
import re
import sys

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))

# json 的值类型 → C++ ValueType 枚举名
VALUE_TYPES = {
    "none": "ValueType::kNone",
    "bool": "ValueType::kBool",
    "int": "ValueType::kInt",
    "color": "ValueType::kColor",
    "text": "ValueType::kText",
}

# json 的 selector 模式 → C++ SelPolicy 枚举名
SEL_MODES = {
    "forbidden": "SelPolicy::kForbidden",
    "empty_ok": "SelPolicy::kEmptyOk",
    "default": "SelPolicy::kDefault",
    "required": "SelPolicy::kRequired",
}

# json 的 patch 形状 → C++ PatchShape 枚举名
PATCH_SHAPES = {
    "none": "PatchShape::kNone",
    "top_enable": "PatchShape::kTopEnable",
    "element": "PatchShape::kElement",
    "raw": "PatchShape::kRaw",
    "zoom": "PatchShape::kZoom",
}

# 命令落到哪一类节点 → C++ NodeTarget 枚举名（2026-12-09）
# ★ 这是**分发器**要用的信息（去哪个节点调 hot_apply_patch），不是文档装饰：
#   协议表里没有它，分发器就只能假设"所有命令都是 OSD"，或者按编号段去猜。
# ★ 白名单是硬编码的（与 MESSAGE_TABLES 同一道理）：加一类新节点（例如 "ai"）
#   必须同时改这里 + protocol_spec.h 的 NodeTarget + 分发器的 collect_* ——
#   三个地方都得动，正是想要的"多一道人工确认"。
NODE_TARGETS = {
    "osd": "NodeTarget::kOsd",
    "vpss": "NodeTarget::kVpss",
    "record": "NodeTarget::kRecord",
}

IDENT_RE = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")
MNEMONIC_RE = re.compile(r"^[a-z][a-z0-9_]*(\.[a-z0-9_]+)*$")
# MQTT 主题段：只允许字母数字与 _ -（不许通配符 —— 通配符是订阅方的事，不是发布方）
TOPIC_SEG_RE = re.compile(r"^[A-Za-z0-9_\-]+$")

# 方向键：topic 的方向段（cmd / reply / report）是信封的方向枚举，不是可自由命名的东西。
# ★ 键是**语义名**（给人读、对应 C++ 的 TopicDir 枚举），段名（segment）才是 wire 上那一段 ——
#   两者故意分开：reply 的键写全词，段用 rpy（3 字母，与 cmd 同族，且 /rpy 与 /report
#   一眼可辨；若段名也写 /reply，它和 /report 在前缀上几乎分不出来）。
# ★ 元组第二个元素是生成的 topic 常量后缀（k<Comp>Topic<Xxx>）。两者写在同一个元组里，
#   "加了方向却忘了常量名"这种漂移在结构上就不可能出现 —— DIRECTION_KEYS 由它派生。
# ★ 2026-12-03：evt 方向已删除，上行只留 report 一条通道（reports[] 带 suffix）。
DIRECTIONS = (
    ("cmd", "Cmd"),
    ("reply", "Reply"),
    ("report", "Report"),
)
DIRECTION_KEYS = tuple(k for k, _ in DIRECTIONS)
DIRECTION_TOPIC_NAME = dict(DIRECTIONS)
# 方向可以指向的消息表（本文件顶层的表键）。加新表必须同步这里，否则没法接线。
# ★ 空表（[]）算"表存在"：replies 目前没有成员（结果体统一为 ReportBody），
#   这样"这张表还没内容"和"这张表不存在"在生成期就能分开（前者合法，后者报死表）。
MESSAGE_TABLES = ("commands", "replies", "reports")

# 方向的人话说明（只用于 --emit-md 表格的最后一列，不参与 C++ 生成）。
# 与 DIRECTION_KEYS 必须同步 —— 不同步时 validate_transport() 会报错，
# 否则文档表格会静默留空（"少一行没人发现"正是本文件要消灭的那种漂移）。
DIRECTION_NOTES = {
    "cmd": "下行请求（订阅方 = 目标组件）",
    "reply": "命令结果：回带请求的 action，体为统一 ReportBody；replies 表目前为空",
    "report": "上行（事件 + 周期状态）：完整主题 = 本行 + \"/\" + reports[].suffix",
}

CXX_KEYWORDS = {
    "alignas", "alignof", "and", "asm", "auto", "bool", "break", "case", "catch",
    "char", "class", "const", "constexpr", "continue", "default", "delete", "do",
    "double", "else", "enum", "explicit", "export", "extern", "false", "float",
    "for", "friend", "goto", "if", "inline", "int", "long", "mutable", "namespace",
    "new", "noexcept", "not", "nullptr", "operator", "or", "private", "protected",
    "public", "register", "return", "short", "signed", "sizeof", "static", "struct",
    "switch", "template", "this", "throw", "true", "try", "typedef", "typeid",
    "typename", "union", "unsigned", "using", "virtual", "void", "volatile", "while",
}


class GenError(Exception):
    pass


def die(msg):
    raise GenError(msg)


def parse_int(text, where):
    """接受 "0x0101" / "257" / 257 三种写法。"""
    try:
        if isinstance(text, int):
            return text
        s = str(text).strip()
        return int(s, 16) if s.lower().startswith("0x") else int(s, 10)
    except (TypeError, ValueError):
        die("%s: 不是合法整数：%r" % (where, text))


def c_str(text):
    """JSON 字符串 → C++ 字符串字面量（含引号）。UTF-8 原样写入，不转成 \\uXXXX。"""
    return json.dumps(text, ensure_ascii=False)


def load(path):
    try:
        with open(path, "r", encoding="utf-8") as f:
            raw = f.read()
    except OSError as e:
        die("读不到 %s: %s" % (path, e))
    try:
        doc = json.loads(raw)
    except json.JSONDecodeError as e:
        die("%s: JSON 语法错误: %s" % (path, e))
    digest = hashlib.sha256(raw.encode("utf-8")).hexdigest()
    return doc, digest



def validate_transport(doc, bad):
    """transport 段（可选）：topic 的组件段就是信封头的 component，所以只有方向段可配。

    为什么 topic 要进协议真源（2026-12-03）：
      topic 的 <component> 段与 Envelope.component 是**同一个来源**，写在文档散文里
      必然漂移（实测：DESIGN_IPC.md 曾写 evs/v1/media/cmd/{start,stop,set_osd}，
      而媒体协议里根本没有 start / stop / set_osd 这三个动作）。

    为什么每个方向必须显式声明 table（2026-12-03 晚）：
      原来 transport.cmd 与顶层 commands 之间**没有任何机器可校验的链接** ——
      读者只能靠「cmd 和 commands 长得像」去猜，写错（command 少个 s）也没人报错。
      主流做法都是「方向侧显式引用消息类型」：AsyncAPI 3.x 的
      operations[x].messages.$ref、OpenAPI 的 requestBody / responses.$ref、
      gRPC 的 rpc 请求/响应类型位置。消息体本身从不标注方向 ——
      同一条命令既走 cmd 方向（请求）又出现在 reply 方向（结果回带），
      标在消息上根本无法表达（标两遍就自相矛盾）。所以映射只能放方向侧。
    """
    if set(DIRECTION_NOTES) != set(DIRECTION_KEYS):
        bad("gen_protocol.py 内部不一致：DIRECTION_NOTES 与 DIRECTION_KEYS 不同步")
    tr = doc.get("transport")
    if tr is None:
        return
    if not isinstance(tr, dict):
        bad("transport: 必须是对象")
        return

    root = tr.get("root")
    if not isinstance(root, str) or not root:
        bad("transport.root: 必须是非空字符串")
    else:
        for seg in root.split("/"):
            if not TOPIC_SEG_RE.match(seg):
                bad("transport.root: 主题段不合法：%r（只允许字母数字 _ -）" % seg)

    dirs = tr.get("directions")
    if not isinstance(dirs, dict):
        bad("transport.directions: 必须是对象，形如 "
            '{"cmd":{"segment":"cmd","table":"commands"}, ...} —— '
            "只说 transport.cmd 而不写它对应哪张表，读者只能猜")
        return

    got = list(dirs.keys())
    missing = [k for k in DIRECTION_KEYS if k not in got]
    extra = [k for k in got if k not in DIRECTION_KEYS]
    # 文案从 DIRECTION_KEYS 派生，不手写方向名 —— 手写的那份迟早和常量漂开
    want = " / ".join(DIRECTION_KEYS)
    if missing:
        bad("transport.directions: 缺少方向 %s（必须正好是 %s）"
            % (" / ".join(missing), want))
    if extra:
        bad("transport.directions: 未知方向 %s（必须正好是 %s）"
            % (" / ".join(extra), want))

    segs = []
    used = {}
    for key in DIRECTION_KEYS:
        item = dirs.get(key)
        if item is None:
            continue  # 缺键上面已报
        where = "transport.directions.%s" % key
        if not isinstance(item, dict):
            bad("%s: 必须是对象 {segment, table}" % where)
            continue
        seg = item.get("segment")
        if not isinstance(seg, str) or not seg:
            bad("%s.segment: 必须是非空字符串" % where)
        else:
            if not TOPIC_SEG_RE.match(seg):
                bad("%s.segment: 主题段不合法：%r（只允许字母数字 _ -）" % (where, seg))
            segs.append(seg)
        tbl = item.get("table")
        if tbl not in MESSAGE_TABLES:
            bad("%s.table: 必须指向本文件里存在的表（可选 %s），实际 %r"
                % (where, " / ".join(MESSAGE_TABLES), tbl))
        elif not isinstance(doc.get(tbl), list):
            bad("%s.table: 指向的 %s 表在本文件里不存在" % (where, tbl))
        else:
            used.setdefault(tbl, []).append(key)

    if len(segs) == len(DIRECTION_KEYS) and len(set(segs)) != len(segs):
        bad("transport.directions: %d 个方向段必须互不相同"
            "（否则两种消息混在一条主题上，例：reply 段误写成 report 就与状态上报撞）"
            % len(DIRECTION_KEYS))

    # 每张表都必须至少被一个方向引用 —— 否则是死表（加了 reports[] 却没接 report 方向）
    for tbl in MESSAGE_TABLES:
        if not isinstance(doc.get(tbl), list):
            continue  # 表本身不存在是另一条校验的事
        if tbl not in used:
            bad("%s: 没有任何方向引用这张表（死表 —— 要么接线，要么删表）" % tbl)


def validate_reports(doc, bad, cmd_ids):
    """reports 段（可选）：上报表 —— 一条通道装全部上行（事件 + 周期状态）。

    ★ 上报与命令**共用 Envelope.action 的编号空间**（都带组件段），必须跨表唯一 ——
      这一条只在生成期能查（运行期两张表各自自检看不到对方）。
    ★ 2026-12-03：原来的 events / evt 通道已并入这里。判据从「跃变 vs 周期」
      改成「**要不要带 suffix**」—— 带 suffix 就进 reports，完整主题 = /report/<suffix>。
    """
    reps = doc.get("reports")
    if reps is None:
        return
    if not isinstance(reps, list):
        bad("reports: 必须是数组")
        return
    if not reps:
        return  # 空表：没有成员就不必声明段区间 / 枚举名（comm、upgrade 的骨架可能留空）

    seg = doc.get("report_segment")
    if not isinstance(seg, dict) or "min" not in seg or "max" not in seg:
        bad("report_segment: reports 有成员就必须给 report_segment.min / max")
        e_min, e_max = 0, 0xFFFF
    else:
        e_min = parse_int(seg["min"], "report_segment.min")
        e_max = parse_int(seg["max"], "report_segment.max")
        if e_min > e_max:
            bad("report_segment: min > max")

    for key in ("report_enum", "report_array"):
        v = doc.get(key)
        if not isinstance(v, str) or not IDENT_RE.match(v):
            bad("%s: 必须是合法 C++ 标识符（reports 非空时必填）：%r" % (key, v))

    seen_id, seen_name, seen_cxx, seen_suffix = {}, {}, {}, {}
    for i, e in enumerate(reps):
        where = "reports[%d]" % i
        if not isinstance(e, dict):
            bad("%s: 必须是对象" % where)
            continue
        name = e.get("name")
        if isinstance(name, str):
            where = "reports[%d] (%s)" % (i, name)

        # ---- 编号（含跨表撞号检查）----
        try:
            eid = parse_int(e.get("id"), where + ".id")
        except GenError as ex:
            bad(str(ex))
            eid = None
        if eid is not None:
            if eid < e_min or eid > e_max:
                bad("%s: 编号 0x%04X 不在上报段 [0x%04X, 0x%04X] 内"
                    % (where, eid, e_min, e_max))
            if eid == 0:
                bad("%s: 编号 0 保留（kNone）" % where)
            if eid in seen_id:
                bad("%s: 编号 0x%04X 与 %s 重复" % (where, eid, seen_id[eid]))
            else:
                seen_id[eid] = where
            if eid in cmd_ids:
                bad("%s: 编号 0x%04X 与命令 %s 撞号（两者共用 Envelope.action 的编号空间）"
                    % (where, eid, cmd_ids[eid]))

        # ---- 助记符 / 枚举名 / topic 后缀 ----
        if not isinstance(name, str) or not MNEMONIC_RE.match(name):
            bad("%s.name: 必须是小写点分助记符（如 report.heartbeat）：%r" % (where, name))
        elif name in seen_name:
            bad("%s: 助记符与 %s 重复" % (where, seen_name[name]))
        else:
            seen_name[name] = where

        cxx = e.get("cxx")
        if not isinstance(cxx, str) or not IDENT_RE.match(cxx):
            bad("%s.cxx: 不是合法的 C++ 标识符：%r" % (where, cxx))
        elif cxx in CXX_KEYWORDS:
            bad("%s.cxx: 不能用 C++ 关键字：%r" % (where, cxx))
        elif cxx in seen_cxx:
            bad("%s: 枚举名与 %s 重复" % (where, seen_cxx[cxx]))
        else:
            seen_cxx[cxx] = where

        sfx = e.get("suffix")
        if not isinstance(sfx, str) or not sfx:
            bad("%s.suffix: 必须是非空字符串（topic 最后一段）" % where)
        elif not TOPIC_SEG_RE.match(sfx):
            bad("%s.suffix: 不能含 '/' 且只允许字母数字 _ -：%r" % (where, sfx))
        elif sfx in seen_suffix:
            bad("%s: topic 后缀与 %s 重复" % (where, seen_suffix[sfx]))
        else:
            seen_suffix[sfx] = where

        # ---- 传输策略 ----
        qos = e.get("qos")
        if isinstance(qos, bool) or not isinstance(qos, int) or qos < 0 or qos > 2:
            bad("%s.qos: 必须是 0 / 1 / 2" % where)
        if not isinstance(e.get("retain"), bool):
            bad("%s.retain: 必须是 true / false" % where)


def validate(doc, path):
    """把 json 的全部约束查一遍，一次把所有问题列出来（不是遇到第一条就退出）。"""
    errs = []

    def bad(msg):
        errs.append(msg)

    if not isinstance(doc, dict):
        die("%s: 顶层必须是对象" % path)
    if doc.get("schema") != 1:
        bad("schema: 必须是 1（当前 %r）" % doc.get("schema"))
    # ★ 2026-12-03：原来的 target 键已删（它从未被消费，与 component 完全重复；
    #   信封改造后 target 这个名字只作废不复用）。
    for key in ("component", "enum", "spec_array"):
        if not isinstance(doc.get(key), str) or not doc.get(key):
            bad("%s: 必须是非空字符串" % key)
    for key in ("enum", "spec_array"):
        v = doc.get(key)
        if isinstance(v, str) and not IDENT_RE.match(v):
            bad("%s: 不是合法的 C++ 标识符：%r" % (key, v))

    seg = doc.get("id_segment") or {}
    if not isinstance(seg, dict) or "min" not in seg or "max" not in seg:
        bad("id_segment: 必须给 min / max")
        seg_min, seg_max = 0, 0xFFFF
    else:
        seg_min = parse_int(seg["min"], "id_segment.min")
        seg_max = parse_int(seg["max"], "id_segment.max")
        if seg_min > seg_max:
            bad("id_segment: min > max")

    limits = doc.get("limits") or {}
    if not isinstance(limits, dict):
        bad("limits: 必须是对象")
        limits = {}
    for key in ("selector_bytes", "text_bytes"):
        if not isinstance(limits.get(key), int) or limits[key] <= 0:
            bad("limits.%s: 必须是正整数" % key)

    cmds = doc.get("commands")
    if not isinstance(cmds, list) or not cmds:
        die("%s: commands 必须是非空数组" % path)

    seen_id, seen_name, seen_cxx = {}, {}, {}
    for i, c in enumerate(cmds):
        where = "commands[%d]" % i
        if not isinstance(c, dict):
            bad("%s: 必须是对象" % where)
            continue
        name = c.get("name")
        if isinstance(name, str):
            where = "commands[%d] (%s)" % (i, name)

        # ---- 编号 ----
        try:
            cid = parse_int(c.get("id"), where + ".id")
        except GenError as e:
            bad(str(e))
            cid = None
        if cid is not None:
            if cid < seg_min or cid > seg_max:
                bad("%s: 编号 0x%04X 不在段 [0x%04X, 0x%04X] 内"
                    % (where, cid, seg_min, seg_max))
            if cid == 0:
                bad("%s: 编号 0 保留（kNone）" % where)
            if cid in seen_id:
                bad("%s: 编号 0x%04X 与 %s 重复" % (where, cid, seen_id[cid]))
            else:
                seen_id[cid] = where

        # ---- 助记符 / 枚举名 ----
        if not isinstance(name, str) or not MNEMONIC_RE.match(name):
            bad("%s.name: 必须是小写点分助记符（如 osd.crosshair.size）：%r" % (where, name))
        elif name in seen_name:
            bad("%s: 助记符与 %s 重复" % (where, seen_name[name]))
        else:
            seen_name[name] = where

        cxx = c.get("cxx")
        if not isinstance(cxx, str) or not IDENT_RE.match(cxx):
            bad("%s.cxx: 不是合法的 C++ 标识符：%r" % (where, cxx))
        elif cxx in CXX_KEYWORDS:
            bad("%s.cxx: 不能用 C++ 关键字：%r" % (where, cxx))
        elif cxx in seen_cxx:
            bad("%s: 枚举名与 %s 重复" % (where, seen_cxx[cxx]))
        else:
            seen_cxx[cxx] = where

        # ---- 值 ----
        val = c.get("value")
        if not isinstance(val, dict) or val.get("type") not in VALUE_TYPES:
            bad("%s.value: type 必须是 %s 之一" % (where, "/".join(sorted(VALUE_TYPES))))
        else:
            t = val["type"]
            if t == "int":
                if not isinstance(val.get("min"), int) or not isinstance(val.get("max"), int):
                    bad("%s.value: int 必须给 min / max" % where)
                elif val["min"] > val["max"]:
                    bad("%s.value: min > max" % where)
            if t == "text":
                ml = val.get("max_len")
                if not isinstance(ml, int) or ml <= 0:
                    bad("%s.value: text 必须给正整数 max_len" % where)
                elif isinstance(limits.get("text_bytes"), int) and ml > limits["text_bytes"]:
                    bad("%s.value: max_len %d 超过 limits.text_bytes %d"
                        % (where, ml, limits["text_bytes"]))

        # ---- selector ----
        sel = c.get("selector")
        if not isinstance(sel, dict) or sel.get("mode") not in SEL_MODES:
            bad("%s.selector: mode 必须是 %s 之一" % (where, "/".join(sorted(SEL_MODES))))
            sel_mode = None
        else:
            sel_mode = sel["mode"]
            if sel_mode == "default":
                if not isinstance(sel.get("value"), str) or not sel["value"]:
                    bad("%s.selector: mode=default 必须给 value" % where)
                elif isinstance(limits.get("selector_bytes"), int) and \
                        len(sel["value"].encode("utf-8")) > limits["selector_bytes"]:
                    bad("%s.selector: 默认值超过 limits.selector_bytes" % where)
            elif sel.get("value"):
                bad("%s.selector: mode=%s 不该给 value" % (where, sel_mode))

        # ---- patch / action ----
        patch = c.get("patch")
        action = c.get("action")
        if not isinstance(action, bool):
            bad("%s.action: 必须是 true / false" % where)
        if not isinstance(patch, dict) or patch.get("shape") not in PATCH_SHAPES:
            bad("%s.patch: shape 必须是 %s 之一" % (where, "/".join(sorted(PATCH_SHAPES))))
            shape = None
        else:
            shape = patch["shape"]
            if shape == "element":
                if not isinstance(patch.get("field"), str) or not IDENT_RE.match(patch["field"]):
                    bad("%s.patch: shape=element 必须给合法 field（如 color / size）" % where)
                if sel_mode == "forbidden":
                    bad("%s: shape=element 但 selector.mode=forbidden（元素级必须能寻址）" % where)
            elif shape == "zoom":
                # zoom 的键名也在 json 里给（现在是 ratio；将来加中心点就多一个命令，
                # 不必改引擎）—— 与 element 同一口径：形状定结构，field 定键名。
                if not isinstance(patch.get("field"), str) or not IDENT_RE.match(patch["field"]):
                    bad("%s.patch: shape=zoom 必须给合法 field（如 ratio）" % where)
                if sel_mode != "forbidden":
                    bad("%s: shape=zoom 只做整节点级参数，selector 必须是 forbidden" % where)
            elif patch.get("field"):
                bad("%s.patch: shape=%s 不该给 field" % (where, shape))

        if isinstance(action, bool) and shape is not None:
            if action and shape != "none":
                bad("%s: action=true 但 patch.shape=%s" % (where, shape))
            if not action and shape == "none":
                bad("%s: action=false 但 patch.shape=none（分发器会不知道该怎么落地）" % where)

        if shape == "top_enable" and isinstance(val, dict) and val.get("type") != "bool":
            bad("%s: shape=top_enable 只对 bool 有意义" % where)
        if shape == "raw" and isinstance(val, dict) and val.get("type") != "text":
            bad("%s: shape=raw 只对 text 有意义" % where)
        # zoom 的值是"百分比整数"（100 = 1.0×）：wire 上只有 int/bool/color/text
        # 四种值类型，没有 float —— 用整数百分比既不用给协议加浮点 TypeLV，
        # 也不会出现 2.4999999 这种线上不一致（口径见 protocol/README.md §3）。
        if shape == "zoom" and isinstance(val, dict) and val.get("type") != "int":
            bad("%s: shape=zoom 只对 int 有意义（百分比倍数，100 = 1.0×）" % where)

        # ---- 落到哪一类节点（2026-12-09，分发器要用）----
        node = c.get("node")
        if not isinstance(node, str) or node not in NODE_TARGETS:
            bad("%s.node: 必须是 %s 之一（分发器据此选 collect_* / hot_*）"
                % (where, "/".join(sorted(NODE_TARGETS))))
        elif shape == "element" and node != "osd":
            bad("%s: shape=element 只对 node=osd 有意义（别的节点没有 elements 树）" % where)

        if "since" in c and not isinstance(c["since"], int):
            bad("%s.since: 必须是整数" % where)

    # ★ 2026-12-03：evt / events 通道已删除，旧键留在文件里必须**报错**。
    #   生成器只认 MESSAGE_TABLES 里的表，残留的 events 会被静默忽略
    #   （不报错、不生成）—— 那是最危险的一种漂移：文件看着还有这张表，实际没接线。
    if "events" in doc:
        bad("events: 该表已删除（2026-12-03 并入 reports）；请把成员搬到 reports[]，"
            "旧键留着不会被生成，只会让人以为它还在")
    for key, new_key in (("event_segment", "report_segment"),
                         ("event_enum", "report_enum"),
                         ("event_array", "report_array")):
        if key in doc:
            bad("%s: 已随 evt 通道删除；对应的新键是 %s" % (key, new_key))

    # 通用兜底：顶层出现「看起来像消息表」的键（非空 list，成员是带 id 的对象）
    # 却没登记进 MESSAGE_TABLES —— 加了表却忘了接线，生成器会当它不存在。
    # （notes 是 list of str，不会被误抓。）
    for key, val in doc.items():
        if key in MESSAGE_TABLES or not isinstance(val, list) or not val:
            continue
        if isinstance(val[0], dict) and "id" in val[0]:
            bad("%s: 顶层有这张表但 MESSAGE_TABLES 里没有它（生成器会静默忽略）—— "
                "要么登记进 MESSAGE_TABLES 并接方向，要么删掉" % key)

    # transport / reports 是**可选**段（comm / upgrade 的骨架暂时没有），有就校验。
    validate_transport(doc, bad)
    validate_reports(doc, bad, seen_id)

    if errs:
        msg = "%s 校验失败（%d 条）：\n  - " % (path, len(errs)) + "\n  - ".join(errs)
        die(msg)


def gen_header(doc, digest, rel_json):
    guard = "EVS_COMM_PROTOCOL_%s_PROTOCOL_GEN_H" % doc["component"].upper()
    enum = doc["enum"]
    limits = doc["limits"]
    seg = doc["id_segment"]
    comp = doc["component"]                 # "media"
    Comp = comp[:1].upper() + comp[1:]      # "Media"（C++ 常量前缀）

    out = []
    out.append("// ============================================================")
    out.append("// 本文件由脚本生成，**不要手改**（改了会在 --check 里被判为漂移）")
    out.append("//")
    out.append("//   源文件：%s（sha256 %s…）" % (rel_json, digest[:16]))
    out.append("//   重新生成：python3 scripts/protocol/gen_protocol.py --in %s" % rel_json)
    out.append("//")
    out.append("// 手工要改的东西请改 json。引擎（protocol_spec.h / CheckParam / 各线格式解码入口）")
    out.append("// 是手写的，与「有哪些命令」无关。")
    out.append("// ============================================================")
    out.append("")
    out.append("#ifndef %s" % guard)
    out.append("#define %s" % guard)
    out.append("")
    out.append('#include "protocol_spec.h"')
    out.append("")
    out.append("#include <cstddef>")
    out.append("#include <cstdint>")
    out.append("")
    out.append("namespace evs {")
    out.append("namespace cmd {")
    out.append("")
    out.append("// 编号段 [%s, %s]；数值只许追加，禁止复用。" % (seg["min"], seg["max"]))
    out.append("enum class %s : uint16_t" % enum)
    out.append("{")
    out.append("  kNone = 0x0000,")
    for c in doc["commands"]:
        cid = parse_int(c["id"], c["name"])
        out.append("  %s = 0x%04X, // %s —— %s" % (c["cxx"], cid, c["name"], c.get("note", "")))
    out.append("};")
    out.append("")
    out.append("// 协议声明的上限（与 json 的 limits 同源）")
    out.append("const size_t kSelectorMaxLen = %d;" % limits["selector_bytes"])
    out.append("const size_t kTextValueMaxLen = %d;" % limits["text_bytes"])
    out.append("")
    # ---- transport：topic 常量（组件段与 component 同源，手写必漂）----
    tr = doc.get("transport")
    if tr:
        dirs = tr["directions"]
        segs = {k: dirs[k]["segment"] for k in DIRECTION_KEYS}
        out.append("// ---- 传输：topic（MQTT）----")
        out.append("// ★ 第 3 段就是信封头的 component，与 json 的 component **同源**：")
        out.append("//   同一信息不许手写两处（手写必漂 —— 曾出现文档写 set_osd、协议里没有这个动作）。")
        out.append("// ★ 方向段只到 %s，**不带动作**：action 已经是信封头的字段，"
                   % " / ".join(DIRECTION_KEYS))
        out.append("//   topic 再带一个动作就是双重寻址（两个「谁说了算」的源）。")
        out.append("// ★ %s 是**前缀**：完整主题 = k%sTopic%s + \"/\" + reports[].suffix"
                   % (segs["report"], Comp, DIRECTION_TOPIC_NAME["report"]))
        out.append('const char *const k%sTopicRoot = %s;' % (Comp, c_str(tr["root"])))
        for key, name in DIRECTIONS:
            out.append('const char *const k%sTopic%s = %s;' %
                       (Comp, name, c_str("%s/%s/%s" % (tr["root"], comp, segs[key]))))
        out.append('// 订阅通配（只想收自己的命令 / 想收全部上报时用；# 只能用于订阅，不能用于发布）')
        out.append('const char *const k%sTopicCmdWildcard = %s;' %
                   (Comp, c_str("%s/%s/%s/#" % (tr["root"], comp, segs["cmd"]))))
        out.append('const char *const k%sTopic%sWildcard = %s;' %
                   (Comp, DIRECTION_TOPIC_NAME["report"],
                    c_str("%s/%s/%s/#" % (tr["root"], comp, segs["report"]))))
        out.append("")
        out.append("// ---- 方向 → 消息表（生成期已保证：每张表至少被一个方向引用）----")
        out.append("// 为什么需要这张表：靠「cmd」和「commands」名字相似来暗示对应关系等于没定义 ——")
        out.append("// 写错（command 少个 s）不报错，读代码的人也只能猜。主流做法都是「方向侧显式")
        out.append("// 引用消息类型」（AsyncAPI 3.x 的 operations.messages.$ref、OpenAPI 的")
        out.append("// requestBody / responses.$ref、gRPC 的 rpc 请求/响应位置）；消息体本身不标方向 ——")
        out.append("// ★ 同一条命令既走 cmd（请求）又出现在 reply（结果回带），标在消息上无法表达。")
        out.append("// ★ 键与段名故意不同：reply 的键是全词（对 TopicDir::kReply），段是 \"rpy\" ——")
        out.append("//   3 字母、与 cmd 同族，且与 /report 一眼可辨（/reply 与 /report 前缀几乎相同）。")
        for key in DIRECTION_KEYS:
            item = dirs[key]
            out.append("//   %-6s → /%-6s → %s" % (key, item["segment"], item["table"]))
        out.append("//   注意 replies 目前是**空表**（结果体统一为 ReportBody，没有成员可登记），")
        out.append("//   空表也照常出现在这张映射里 ——「表还没内容」和「表不存在」是两件事。")
        out.append("// 用法：ParseTopic() 得到 TopicDir → ToString(dir) → Find%sDirection()" % Comp)
        out.append("//       → ->table 决定去查哪张表（上报分发器靠它按表分派，不靠 switch 硬编码）。")
        out.append("struct DirectionSpec")
        out.append("{")
        out.append('  const char *segment; // topic 里的方向段：%s'
                              % " / ".join('"%s"' % dirs[k]["segment"] for k in DIRECTION_KEYS))
        out.append('  const char *table;   // 本协议里的消息表键："%s"'
                              % '" / "'.join(MESSAGE_TABLES))
        out.append("};")
        out.append("extern const DirectionSpec k%sDirections[];" % Comp)
        out.append("extern const size_t k%sDirectionsCount;" % Comp)
        out.append("")
        out.append("// 方向段 → 方向表项（未知返回 NULL；大小写敏感，与 topic 段一致）")
        out.append("const DirectionSpec *Find%sDirection(const char *segment);" % Comp)
        out.append("")

    out.append("// 参数表：%d 条命令的全部静态知识（引擎只读表，不认具体助记符）" % len(doc["commands"]))
    out.append("extern const ParamSpec %s[];" % doc["spec_array"])
    out.append("extern const size_t %sCount;" % doc["spec_array"])
    out.append("")
    out.append("// 枚举 → 助记符（日志/回执用；未知编号返回 \"unknown\"）")
    out.append("const char *ToString(%s p);" % enum)
    out.append("// 助记符（不区分大小写）或编号（十进制 / 0x 前缀）→ 枚举；失败返回 false 且不写 *out")
    out.append("bool Parse%s(const char *text, %s *out);" % (enum, enum))
    out.append("// 编号 → 表项（未知返回 NULL）")
    out.append("const ParamSpec *Find%s(uint16_t cmd);" % enum)
    out.append("")
    out.append("// 表自检（单测 / 启动时调一次）：查重复、查段外、查策略自相矛盾、查漏项")
    out.append("bool Validate%sTable(std::string *err);" % enum)
    out.append("")

    # ---- 上报（上行 report）----
    reps = doc.get("reports")
    if reps:
        r_enum = doc["report_enum"]
        r_arr = doc["report_array"]
        r_seg = doc.get("report_segment") or {}
        out.append("// ---- 上报（上行 report）：与命令**共用** Envelope.action 的编号空间 ----")
        out.append("// 上报没有 value / selector / patch；它多出来的是 topic 后缀与 QoS/retain 策略")
        out.append("// （heartbeat / offline 必须 retain=1，否则云端一连上不知道设备在不在）。")
        out.append("// 编号段 [%s, %s]；与命令表**跨表唯一**（撞号在 Validate%sTable 里报出）。"
                   % (r_seg.get("min", "?"), r_seg.get("max", "?"), r_enum))
        out.append("// ★ 2026-12-03：原来的 evt 通道已并入这里 —— 上行只有 /report/<suffix> 一条通道。")
        out.append("enum class %s : uint16_t" % r_enum)
        out.append("{")
        out.append("  kNone = 0x0000,")
        for e in reps:
            eid = parse_int(e["id"], e["name"])
            out.append("  %s = 0x%04X, // %s —— %s"
                       % (e["cxx"], eid, e["name"], e.get("note", "")))
        out.append("};")
        out.append("")
        out.append("// 上报表：%d 条的静态知识（含 topic 后缀 / qos / retain）" % len(reps))
        out.append("extern const ReportSpec %s[];" % r_arr)
        out.append("extern const size_t %sCount;" % r_arr)
        out.append("")
        out.append("// 编号 → 上报表项（未知返回 NULL）")
        out.append("const ReportSpec *Find%s(uint16_t id);" % r_enum)
        out.append("// 编号 → 完整 topic（如 \"evs/v1/media/report/heartbeat\"）；未知编号返回 NULL")
        out.append("const char *%sTopic(uint16_t id);" % r_enum)
        out.append("// 编号 → 助记符（日志/回执用；未知返回 \"unknown\"）")
        out.append("const char *ToString(%s e);" % r_enum)
        out.append("// 助记符（不区分大小写）或编号（十进制 / 0x 前缀）→ 枚举；失败返回 false 且不写 *out")
        out.append("bool Parse%s(const char *text, %s *out);" % (r_enum, r_enum))
        out.append("// 上报表自检：查重复 / 查后缀 / **与命令表跨表撞号** / 查漏项")
        out.append("bool Validate%sTable(std::string *err);" % r_enum)
        out.append("")

    out.append("} // namespace cmd")
    out.append("} // namespace evs")
    out.append("")
    out.append("#endif // %s" % guard)
    out.append("")
    return "\n".join(out)


def gen_source(doc, digest, rel_json):
    enum = doc["enum"]
    arr = doc["spec_array"]
    comp = doc["component"]
    Comp = comp[:1].upper() + comp[1:]
    tr = doc.get("transport")

    out = []
    out.append("// ============================================================")
    out.append("// 本文件由脚本生成，**不要手改**")
    out.append("//   源文件：%s（sha256 %s…）" % (rel_json, digest[:16]))
    out.append("// ============================================================")
    out.append("")
    out.append('#include "%s_protocol_gen.h"' % doc["component"])
    out.append("")
    out.append("#include <cstring>")
    out.append("#include <string>")
    out.append("")
    out.append("namespace evs {")
    out.append("namespace cmd {")
    out.append("")
    out.append("// 字段顺序必须与 protocol_spec.h 的 ParamSpec **完全一致**（POD 静态初始化）")
    out.append("const ParamSpec %s[] = {" % arr)
    for c in doc["commands"]:
        cid = parse_int(c["id"], c["name"])
        val = c["value"]
        vtype = VALUE_TYPES[val["type"]]
        vmin = val["min"] if val["type"] == "int" else 0
        vmax = val["max"] if val["type"] == "int" else 0
        max_len = val["max_len"] if val["type"] == "text" else 0

        sel = c["selector"]
        spol = SEL_MODES[sel["mode"]]
        sdef = c_str(sel["value"]) if sel["mode"] == "default" else "NULL"

        patch = c["patch"]
        shape = PATCH_SHAPES[patch["shape"]]
        field = c_str(patch["field"]) if patch.get("field") else "NULL"

        out.append("  // %s：%s（落到 %s）" % (c["name"], c.get("note", ""), c["node"]))
        out.append("  {0x%04X, %s, %s, %s, %s, %s, %d, %d, %d, %s, %s, %s, %s, %s}," % (
            cid, c_str(c["name"]), c_str(c["cxx"]), vtype, spol, sdef,
            vmin, vmax, max_len, shape, field,
            "true" if c["action"] else "false",
            c_str(c.get("note", "")),
            NODE_TARGETS[c["node"]]))
    out.append("};")
    out.append("")
    out.append("const size_t %sCount = sizeof(%s) / sizeof(%s[0]);" % (arr, arr, arr))
    out.append("")
    out.append("const char *ToString(%s p)" % enum)
    out.append("{")
    out.append("  const ParamSpec *s = Find%s(static_cast<uint16_t>(p));" % enum)
    out.append("  return (s != NULL) ? s->name : \"unknown\";")
    out.append("}")
    out.append("")
    out.append("bool Parse%s(const char *text, %s *out)" % (enum, enum))
    out.append("{")
    out.append("  if (out == NULL || text == NULL || text[0] == '\\0')")
    out.append("    return false;")
    out.append("  // 先按助记符查（不区分大小写）")
    out.append("  {")
    out.append("    const ParamSpec *s = FindSpecByName(%s, %sCount, text);" % (arr, arr))
    out.append("    if (s != NULL)")
    out.append("    {")
    out.append("      *out = static_cast<%s>(s->cmd);" % enum)
    out.append("      return true;")
    out.append("    }")
    out.append("  }")
    out.append("  // 再按编号查（十进制或 0x 前缀），与 JSON 里 cmd 写数字的口径一致")
    out.append("  {")
    out.append("    const bool hex = (text[0] == '0' && (text[1] == 'x' || text[1] == 'X'));")
    out.append("    const char *p = hex ? text + 2 : text;")
    out.append("    if (*p == '\\0')")
    out.append("      return false;")
    out.append("    uint32_t v = 0;")
    out.append("    for (; *p != '\\0'; ++p)")
    out.append("    {")
    out.append("      uint32_t d;")
    out.append("      if (*p >= '0' && *p <= '9')")
    out.append("        d = static_cast<uint32_t>(*p - '0');")
    out.append("      else if (hex && *p >= 'a' && *p <= 'f')")
    out.append("        d = static_cast<uint32_t>(*p - 'a' + 10);")
    out.append("      else if (hex && *p >= 'A' && *p <= 'F')")
    out.append("        d = static_cast<uint32_t>(*p - 'A' + 10);")
    out.append("      else")
    out.append("        return false;")
    out.append("      v = v * (hex ? 16u : 10u) + d;")
    out.append("      if (v > 0xFFFFu)")
    out.append("        return false;")
    out.append("    }")
    out.append("    const ParamSpec *s = Find%s(static_cast<uint16_t>(v));" % enum)
    out.append("    if (s == NULL)")
    out.append("      return false;")
    out.append("    *out = static_cast<%s>(v);" % enum)
    out.append("    return true;")
    out.append("  }")
    out.append("}")
    out.append("")
    out.append("const ParamSpec *Find%s(uint16_t cmd)" % enum)
    out.append("{")
    out.append("  return FindSpec(%s, %sCount, cmd);" % (arr, arr))
    out.append("}")
    out.append("")
    out.append("bool Validate%sTable(std::string *err)" % enum)
    out.append("{")
    out.append("  if (!ValidateSpecTable(%s, %sCount, err))" % (arr, arr))
    out.append("    return false;")
    out.append("  // 表项数必须等于生成时 json 里的命令数（防手改生成物造成漏项/多项）")
    out.append("  const size_t kDeclared = %d;" % len(doc["commands"]))
    out.append("  if (%sCount != kDeclared)" % arr)
    out.append("  {")
    out.append("    if (err != NULL)")
    out.append("      *err = \"表项数 \" + std::to_string(%sCount) +" % arr)
    out.append("             \" 与枚举声明的 \" + std::to_string(kDeclared) +")
    out.append("             \" 不一致（生成物被手改过？）\";")
    out.append("    return false;")
    out.append("  }")
    out.append("  return true;")
    out.append("}")
    out.append("")

    # ---- 上报表实现（上行 report）----
    reps = doc.get("reports")
    if reps:
        r_enum = doc["report_enum"]
        r_arr = doc["report_array"]
        out.append("// ---- 上报表（上行 report）：与命令表同构，多出 topic 后缀 + qos/retain ----")
        out.append("")
        out.append("// 字段顺序必须与 protocol_spec.h 的 ReportSpec **完全一致**（POD 静态初始化）")
        out.append("const ReportSpec %s[] = {" % r_arr)
        for e in reps:
            eid = parse_int(e["id"], e["name"])
            out.append("  // %s：%s" % (e["name"], e.get("note", "")))
            out.append("  {0x%04X, %s, %s, %s, %d, %s, %s}," % (
                eid, c_str(e["name"]), c_str(e["cxx"]), c_str(e["suffix"]),
                e["qos"], "true" if e["retain"] else "false", c_str(e.get("note", ""))))
        out.append("};")
        out.append("")
        out.append("const size_t %sCount = sizeof(%s) / sizeof(%s[0]);" % (r_arr, r_arr, r_arr))
        out.append("")
        out.append("const ReportSpec *Find%s(uint16_t id)" % r_enum)
        out.append("{")
        out.append("  return FindReport(%s, %sCount, id);" % (r_arr, r_arr))
        out.append("}")
        out.append("")

        if tr:
            base = "%s/%s/%s" % (tr["root"], comp, tr["directions"]["report"]["segment"])
            out.append("const char *%sTopic(uint16_t id)" % r_enum)
            out.append("{")
            out.append("  // 完整主题在这里拼好（不在运行期拼字符串：无堆分配、可当常量用）")
            out.append("  switch (id)")
            out.append("  {")
            for e in reps:
                eid = parse_int(e["id"], e["name"])
                out.append("  case 0x%04X: // %s" % (eid, e["name"]))
                out.append("    return %s;" % c_str("%s/%s" % (base, e["suffix"])))
            out.append("  default:")
            out.append("    return NULL;")
            out.append("  }")
            out.append("}")
            out.append("")

        out.append("const char *ToString(%s e)" % r_enum)
        out.append("{")
        out.append("  const ReportSpec *s = Find%s(static_cast<uint16_t>(e));" % r_enum)
        out.append("  return (s != NULL) ? s->name : \"unknown\";")
        out.append("}")
        out.append("")
        out.append("bool Parse%s(const char *text, %s *out)" % (r_enum, r_enum))
        out.append("{")
        out.append("  if (out == NULL || text == NULL || text[0] == '\\0')")
        out.append("    return false;")
        out.append("  // 先按助记符查（不区分大小写）")
        out.append("  {")
        out.append("    const ReportSpec *s = FindReportByName(%s, %sCount, text);" % (r_arr, r_arr))
        out.append("    if (s != NULL)")
        out.append("    {")
        out.append("      *out = static_cast<%s>(s->id);" % r_enum)
        out.append("      return true;")
        out.append("    }")
        out.append("  }")
        out.append("  // 再按编号查（十进制或 0x 前缀），与 JSON 里 action 写数字的口径一致")
        out.append("  {")
        out.append("    const bool hex = (text[0] == '0' && (text[1] == 'x' || text[1] == 'X'));")
        out.append("    const char *p = hex ? text + 2 : text;")
        out.append("    if (*p == '\\0')")
        out.append("      return false;")
        out.append("    uint32_t v = 0;")
        out.append("    for (; *p != '\\0'; ++p)")
        out.append("    {")
        out.append("      uint32_t d;")
        out.append("      if (*p >= '0' && *p <= '9')")
        out.append("        d = static_cast<uint32_t>(*p - '0');")
        out.append("      else if (hex && *p >= 'a' && *p <= 'f')")
        out.append("        d = static_cast<uint32_t>(*p - 'a' + 10);")
        out.append("      else if (hex && *p >= 'A' && *p <= 'F')")
        out.append("        d = static_cast<uint32_t>(*p - 'A' + 10);")
        out.append("      else")
        out.append("        return false;")
        out.append("      v = v * (hex ? 16u : 10u) + d;")
        out.append("      if (v > 0xFFFFu)")
        out.append("        return false;")
        out.append("    }")
        out.append("    const ReportSpec *s = Find%s(static_cast<uint16_t>(v));" % r_enum)
        out.append("    if (s == NULL)")
        out.append("      return false;")
        out.append("    *out = static_cast<%s>(v);" % r_enum)
        out.append("    return true;")
        out.append("  }")
        out.append("}")
        out.append("")
        out.append("bool Validate%sTable(std::string *err)" % r_enum)
        out.append("{")
        out.append("  if (!ValidateReportTable(%s, %sCount, err))" % (r_arr, r_arr))
        out.append("    return false;")
        out.append("  // 表项数必须等于生成时 json 里的上报条数（防手改生成物造成漏项/多项）")
        out.append("  const size_t kDeclared = %d;" % len(reps))
        out.append("  if (%sCount != kDeclared)" % r_arr)
        out.append("  {")
        out.append("    if (err != NULL)")
        out.append("      *err = \"上报表项数 \" + std::to_string(%sCount) +" % r_arr)
        out.append("             \" 与生成时声明的 \" + std::to_string(kDeclared) +")
        out.append("             \" 不一致（生成物被手改过？）\";")
        out.append("    return false;")
        out.append("  }")
        out.append("  // ★ 跨表撞号：上报与命令共用 Envelope.action 的编号空间，运行期两张表看不到对方")
        out.append("  for (size_t i = 0; i < %sCount; ++i)" % r_arr)
        out.append("  {")
        out.append("    if (FindSpec(%s, %sCount, %s[i].id) != NULL)" % (arr, arr, r_arr))
        out.append("    {")
        out.append("      if (err != NULL)")
        out.append("        *err = std::string(\"上报 \") + %s[i].name +" % r_arr)
        out.append("               \" 的编号与命令表撞号（两者共用 action 编号空间）\";")
        out.append("      return false;")
        out.append("    }")
        out.append("  }")
        out.append("  return true;")
        out.append("}")
        out.append("")

    # ---- 方向 → 消息表实现（表的有效性已在生成期 validate_transport 查过）----
    if tr:
        dirs = tr["directions"]
        out.append("// ---- 方向 → 消息表 ----")
        out.append("const DirectionSpec k%sDirections[] = {" % Comp)
        for key in DIRECTION_KEYS:
            item = dirs.get(key) or {}
            out.append('  {%s, %s}, // %s 方向 → %s 表'
                       % (c_str(item.get("segment", "")), c_str(item.get("table", "")),
                          key, item.get("table", "")))
        out.append("};")
        out.append("")
        out.append("const size_t k%sDirectionsCount = sizeof(k%sDirections) / sizeof(k%sDirections[0]);"
                   % (Comp, Comp, Comp))
        out.append("")
        out.append("const DirectionSpec *Find%sDirection(const char *segment)" % Comp)
        out.append("{")
        out.append("  if (segment == NULL)")
        out.append("    return NULL;")
        out.append("  for (size_t i = 0; i < k%sDirectionsCount; ++i)" % Comp)
        out.append("  {")
        out.append("    if (std::strcmp(k%sDirections[i].segment, segment) == 0)" % Comp)
        out.append("      return &k%sDirections[i];" % Comp)
        out.append("  }")
        out.append("  return NULL;")
        out.append("}")
        out.append("")

    out.append("} // namespace cmd")
    out.append("} // namespace evs")
    out.append("")
    return "\n".join(out)


def gen_markdown(doc):
    """命令表的 markdown（贴进 README 用）。与代码同源，杜绝文档漂移。"""
    out = []
    out.append("| # | 编号 | 助记符 | `value` 类型 | 合法值 | `patch` 形状 | selector | 落到 | 说明 |")
    out.append("| --- | --- | --- | --- | --- | --- | --- | --- | --- |")
    for i, c in enumerate(doc["commands"], 1):
        val = c["value"]
        t = val["type"]
        if t == "int":
            legal = "%d … %d" % (val["min"], val["max"])
        elif t == "text":
            legal = "≤ %d B" % val["max_len"]
        elif t == "none":
            legal = "—"
        elif t == "bool":
            legal = "true / false"
        else:
            legal = "`#RRGGBB`"
        sel = c["selector"]
        sel_txt = sel["mode"] + ("（`%s`）" % sel["value"] if sel["mode"] == "default" else "")
        shape = "`%s`" % c["patch"]["shape"]
        if c["patch"].get("field"):
            shape += " / `%s`" % c["patch"]["field"]
        out.append("| %d | `%s` | `%s` | %s | %s | %s | %s | `%s` | %s |" % (
            i, c["id"], c["name"], t, legal, shape, sel_txt, c.get("node", ""),
            c.get("note", "")))

    reps = doc.get("reports")
    if reps:
        out.append("")
        out.append("| # | 编号 | 助记符 | topic 后缀 | QoS | retain | 说明 |")
        out.append("| --- | --- | --- | --- | --- | --- | --- |")
        for i, e in enumerate(reps, 1):
            out.append("| %d | `%s` | `%s` | `%s` | %d | %s | %s |" % (
                i, e["id"], e["name"], e.get("suffix", ""), e.get("qos", 0),
                "是" if e.get("retain") else "否", e.get("note", "")))
    tr = doc.get("transport")
    if isinstance(tr, dict) and isinstance(tr.get("directions"), dict):
        dirs = tr["directions"]
        out.append("")
        out.append("| 方向 | 主题 | 消息表 | 说明 |")
        out.append("| --- | --- | --- | --- |")
        for key in DIRECTION_KEYS:
            item = dirs.get(key)
            if not isinstance(item, dict):
                continue
            tbl = item.get("table", "")
            note = DIRECTION_NOTES.get(key, "")
            out.append("| `%s` | `%s/%s/%s` | `%s` | %s |" % (
                key, tr.get("root", ""), doc.get("component", ""),
                item.get("segment", ""), tbl, note))
    return "\n".join(out) + "\n"


def write_if_changed(path, content, check):
    """返回 (status, path)。status ∈ {'same', 'written', 'drift'}"""
    old = None
    if os.path.exists(path):
        with open(path, "r", encoding="utf-8") as f:
            old = f.read()
    if old == content:
        return "same", path
    if check:
        return "drift", path
    tmp = path + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        f.write(content)
    os.replace(tmp, path)  # 原子替换：不会留下半截文件
    return "written", path


def main(argv):
    ap = argparse.ArgumentParser(description="从 <component>.json 生成协议文件（枚举 + 参数表）")
    ap.add_argument("--in", dest="json_path", required=True,
                    help="协议描述 json（如 src/comm/protocol/media.json）")
    ap.add_argument("--out-dir", dest="out_dir", default=None,
                    help="输出目录（默认与 json 同目录）")
    ap.add_argument("--check", action="store_true",
                    help="只校验：生成物与仓库文件不一致则退出码 1")
    ap.add_argument("--emit-md", action="store_true",
                    help="把命令表以 markdown 打到 stdout（方便贴进 README）")
    args = ap.parse_args(argv)

    json_path = args.json_path
    if not os.path.isabs(json_path):
        json_path = os.path.abspath(json_path)
    if not os.path.exists(json_path):
        die("找不到 %s（脚本按当前工作目录解析相对路径；从仓库根执行最稳）" % json_path)
    rel_json = os.path.relpath(json_path, REPO_ROOT)

    doc, digest = load(json_path)
    validate(doc, rel_json)

    if args.emit_md:
        sys.stdout.write(gen_markdown(doc))
        return 0

    out_dir = args.out_dir or os.path.dirname(json_path)
    comp = doc["component"]
    h_path = os.path.join(out_dir, "%s_protocol_gen.h" % comp)
    cpp_path = os.path.join(out_dir, "%s_protocol_gen.cpp" % comp)

    results = [
        (h_path, write_if_changed(h_path, gen_header(doc, digest, rel_json), args.check)),
        (cpp_path, write_if_changed(cpp_path, gen_source(doc, digest, rel_json), args.check)),
    ]

    drift = [p for p, (st, _) in results if st == "drift"]
    if drift:
        sys.stderr.write("协议生成物与 json 不一致（改了 json 但没重新生成？）：\n")
        for p in drift:
            sys.stderr.write("  - %s\n" % os.path.relpath(p, REPO_ROOT))
        sys.stderr.write("修复：python3 scripts/protocol/gen_protocol.py --in %s\n" % rel_json)
        return 1

    if args.check:
        sys.stdout.write("OK：%s 的生成物已是最新（%d 条命令）\n" % (rel_json, len(doc["commands"])))
        return 0

    for p, (st, _) in results:
        sys.stdout.write("%s %s\n" % ("更新" if st == "written" else "未变",
                                      os.path.relpath(p, REPO_ROOT)))
    sys.stdout.write("共 %d 条命令；源 %s（sha256 %s…）\n"
                     % (len(doc["commands"]), rel_json, digest[:16]))
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main(sys.argv[1:]))
    except GenError as e:
        sys.stderr.write("错误：%s\n" % e)
        sys.exit(2)
