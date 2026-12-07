#include "rga_interface.h"

// ============================================================
// 空后端：没有硬件 2D 的平台（或 BUILD_RGA=OFF）用这份实现。
//
// 为什么不是"不编 rga 库、上层 #ifdef 掉调用"：
//   那样每个节点都要写一遍 `#ifdef EVS_ENABLE_RGA`，节点代码就绑死了后端 ——
//   这正是这次把 RGA 收进 platform 层要解决的第一个问题。现在只有 **本文件**
//   知道"没有硬件"，节点代码一句 #ifdef 都不用（`ready()` 为 false 时它们本来
//   就走 CPU 回退，行为与历史上的"未启用 RGA 构建"完全一致）。
//
// backend() 必须返回 "cpu(no-rga)"：T9/T11 与启动日志都按这一串判断
//（"cpu(version-mismatch)" 则是"编译链接都正常、头库版本不匹配"的另一种状态）。
// ============================================================

namespace
{

class NullRga final : public plat::RgaInterface
{
public:
  NullRga() : err_("本构建/本平台没有可用的硬件 2D 后端（rga 子库编译的是 null_rga.cpp）") {}

  bool ready() const override { return false; }

  const char *backend() const override { return "cpu(no-rga)"; }

  const std::string &last_error() const override { return err_; }

  bool blit(const plat::RgaImage &src, const plat::RgaRect &srect, const plat::RgaImage &dst,
            const plat::RgaRect &drect) override
  {
    (void)src;
    (void)srect;
    (void)dst;
    (void)drect;
    err_ = "blit: 没有硬件 2D 后端，请走 CPU 路径";
    return false;
  }

  bool crop_to_origin(const plat::RgaImage &src, const plat::RgaRect &srect,
                      const plat::RgaImage &dst) override
  {
    (void)src;
    (void)srect;
    (void)dst;
    err_ = "crop_to_origin: 没有硬件 2D 后端，请走 CPU 路径";
    return false;
  }

private:
  std::string err_;
};

} // namespace

// 工厂符号由 CMake 选中的那份 TU 提供（本文件 = 空后端）
plat::RgaInterface *plat::CreateRga() { return new NullRga(); }
