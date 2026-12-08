// ============================================================
// T15 验收：VpssNode 的电子变倍 ROI 计算（VpssNode::ZoomRoi，纯函数）
//
// 为什么值得单独测：ROI 的三个约束（4:2:0 偶数对齐 / 落在帧内 / 至少 2×2）任何一条
// 不满足，RGA 的 Precheck 会把**整帧**判成 IM_STATUS_FAILED —— 链路上表现为
// "变倍一开就掉帧"，而日志只会说"blit 失败"。这些边界在真机上很难逐条复现
// （要改配置重启 + 换分辨率），用纯函数断言一次覆盖。
//
// 复用 **同一份实现**（链接 pipeline_api），不在测试里复制逻辑。
// 用法：./bin/test_vpss        （退出码 0 = 全过）
//       由 scripts/tests/run_t15_vpss.sh 调用；make test 会自动带上
// ============================================================
#include "module_vpss.h"

#include <cstdio>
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

// 偶数 + 落在帧内 + 至少 2x2 —— RgaInterface::Precheck 的三条硬约束
bool rect_ok(const plat::RgaRect &r, int src_w, int src_h)
{
  if (r.empty())
    return false;
  if (r.w % 2 || r.h % 2 || r.x % 2 || r.y % 2)
    return false;
  if (r.x < 0 || r.y < 0)
    return false;
  if (r.x + r.w > src_w || r.y + r.h > src_h)
    return false;
  return r.w >= 2 && r.h >= 2;
}

bool same(const plat::RgaRect &a, int x, int y, int w, int h)
{
  return a.x == x && a.y == y && a.w == w && a.h == h;
}

} // namespace

int main()
{
  std::printf("== VpssNode 电子变倍 ROI（ZoomRoi）断言 ==\n");

  // ---- A. 关闭档：ratio <= 1 → 空矩形（调用方据此跳过 blit）----
  check(VpssNode::ZoomRoi(1920, 1080, 1.0, 0.5, 0.5).empty(),
        "A1 ratio=1.0 → 空矩形（不变倍）");
  check(VpssNode::ZoomRoi(1920, 1080, 0.5, 0.5, 0.5).empty(), "A2 ratio=0.5 → 空矩形");
  check(VpssNode::ZoomRoi(1920, 1080, 0.0, 0.5, 0.5).empty(), "A3 ratio=0 → 空矩形");
  check(VpssNode::ZoomRoi(1920, 1080, -2.0, 0.5, 0.5).empty(),
        "A4 ratio<0 → 空矩形（负倍率不崩）");
  check(VpssNode::ZoomRoi(0, 1080, 2.0, 0.5, 0.5).empty(), "A5 源宽=0 → 空矩形");
  check(VpssNode::ZoomRoi(1920, 1, 2.0, 0.5, 0.5).empty(), "A6 源高=1 → 空矩形");

  // ---- B. 中心档：几何必须与"以 (cx,cy) 为中心"一致 ----
  {
    const plat::RgaRect r = VpssNode::ZoomRoi(1920, 1080, 2.0, 0.5, 0.5);
    check(same(r, 480, 270, 960, 540), "B1 1920x1080 @2.0 中心 → (480,270) 960x540");
    check(rect_ok(r, 1920, 1080), "B2 该 ROI 满足 偶数/帧内/≥2x2 三条约束");
    check(r.w * 9 == r.h * 16, "B3 保持 16:9（缩放不变形）");
  }
  {
    const plat::RgaRect r = VpssNode::ZoomRoi(1920, 1080, 4.0, 0.5, 0.5);
    check(same(r, 720, 404, 480, 270), "B4 @4.0 中心 → (720,404) 480x270");
    check(rect_ok(r, 1920, 1080), "B5 @4.0 ROI 合法");
  }
  {
    // 与 RGA 探针实测的 7× 上限档一致（274x154，探针实得）
    const plat::RgaRect r = VpssNode::ZoomRoi(1920, 1080, 7.0, 0.5, 0.5);
    check(same(r, 822, 462, 274, 154), "B6 @7.0 中心 → (822,462) 274x154（探针同值）");
    check(rect_ok(r, 1920, 1080), "B7 @7.0 ROI 合法");
  }

  // ---- C. 取景中心：贴边必须夹紧而不是越界 ----
  {
    const plat::RgaRect r = VpssNode::ZoomRoi(1920, 1080, 2.0, 0.0, 0.0);
    check(same(r, 0, 0, 960, 540), "C1 cx=cy=0 → 贴左上角 (0,0)（夹紧不越界）");
    check(rect_ok(r, 1920, 1080), "C2 左上角 ROI 合法");
  }
  {
    const plat::RgaRect r = VpssNode::ZoomRoi(1920, 1080, 2.0, 1.0, 1.0);
    check(same(r, 960, 540, 960, 540), "C3 cx=cy=1 → 贴右下角 (960,540)");
    check(rect_ok(r, 1920, 1080), "C4 右下角 ROI 合法");
  }
  {
    const plat::RgaRect r = VpssNode::ZoomRoi(1920, 1080, 2.0, 0.25, 0.75);
    check(r.x == 0 && r.y == 540, "C5 cx=0.25 → x 夹到 0；cy=0.75 → y=540");
    check(rect_ok(r, 1920, 1080), "C6 C5 的 ROI 合法");
  }
  {
    // 极端：ratio 大到 ROI 中心框几乎等于整幅，仍必须偶数且帧内
    const plat::RgaRect r = VpssNode::ZoomRoi(1920, 1080, 1.0001, 0.5, 0.5);
    check(rect_ok(r, 1920, 1080), "C7 ratio=1.0001（近似 1:1）仍产出合法 ROI");
    check(r.w >= 2 && r.h >= 2, "C8 C7 的 ROI ≥ 2x2");
  }

  // ---- D. 奇数尺寸源（UVC/PAL 都可能有）----
  {
    const plat::RgaRect r = VpssNode::ZoomRoi(1919, 1079, 2.0, 0.5, 0.5);
    check(rect_ok(r, 1919, 1079), "D1 奇数源 1919x1079 @2.0 → ROI 仍全偶数且在帧内");
  }
  {
    const plat::RgaRect r = VpssNode::ZoomRoi(1024, 576, 1.5, 0.5, 0.5);
    check(rect_ok(r, 1024, 576), "D2 1024x576 @1.5 → ROI 合法");
    check(r.w == 682 && r.h == 384, "D3 1024/1.5=682.67 向下取偶 → 682x384");
  }

  // ---- E. 极小源 / 极端倍率：不能返回 <2x2 ----
  {
    const plat::RgaRect r = VpssNode::ZoomRoi(4, 4, 7.0, 0.5, 0.5);
    check(rect_ok(r, 4, 4), "E1 4x4 源 @7.0 → 仍返回 ≥2x2 且帧内");
  }
  {
    const plat::RgaRect r = VpssNode::ZoomRoi(2, 2, 7.0, 0.5, 0.5);
    check(rect_ok(r, 2, 2), "E2 2x2 源 @7.0 → 退化到 2x2");
  }
  {
    const plat::RgaRect r = VpssNode::ZoomRoi(1920, 1080, 8.0, 0.5, 0.5);
    // 8× 在配置层就被拒（kMaxZoomRatio=7），这里只要求"若绕过配置也给出合法 ROI"
    check(rect_ok(r, 1920, 1080), "E3 @8.0（越过配置上限）仍产出合法 ROI");
  }

  // ---- F. 幂等：同一输入两次调用结果必须一致 ----
  {
    const plat::RgaRect a = VpssNode::ZoomRoi(1280, 720, 3.0, 0.3, 0.7);
    const plat::RgaRect b = VpssNode::ZoomRoi(1280, 720, 3.0, 0.3, 0.7);
    check(same(a, b.x, b.y, b.w, b.h), "F1 同输入两次调用结果一致（无隐藏状态）");
    check(rect_ok(a, 1280, 720), "F2 1280x720 @3.0 偏移中心 ROI 合法");
  }

  std::printf("----------------------------------------\n");
  std::printf("T15 VPSS: %d PASS / %d FAIL\n", g_pass, g_fail);
  return g_fail == 0 ? 0 : 1;
}
