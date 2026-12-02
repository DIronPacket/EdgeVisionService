# FindRga.cmake
# Rockchip RGA 2D 加速（缩放 / 裁剪 / 旋转 / 合成 / 填充 / 马赛克 / OSD）。
# 头文件走 im2d 新 API：rockchip/im2d.h（librga 1.9.x），库名 rga。
#
# 为什么走 NO_DEFAULT_PATH：系统里可能还有一份 librga（apt 装的或别家 SDK 带的旧版）。
# 头文件的 RGA_API_VERSION 与运行期 .so 不匹配时，imcheck() 会在运行期返回
# IM_STATUS_ERROR_VERSION —— 表现是"编译链接都正常，一跑就花屏/什么都不画"。
# 与 FindFFMPEG / FindZLMediaKit / FindMosquitto 同一策略：只用 install/<平台>，
# 找不到就在 configure 阶段失败（早失败优于运行期问题）。
#
# ★ 踩过的坑（P2，2026-12-02）：install/<平台>/include/rockchip/ 下的 RGA 头文件
#   曾是一批 **0 字节占位文件**（拷 SDK 时只拷了 .so 没拷头）。这种状态下
#   find_path 会"成功"，编译则报一堆莫名错误（空头文件里没有任何声明）。
#   所以下面额外做了一次 file(SIZE) 检查，把它变成 configure 期的一条明确报错。
#   真头文件在 3rdparty/<平台>/librga-<ver>/include/，拷到 install 即可。
#
# 消费方：pipeline_api（module_osd），PRIVATE 链接 —— 上层进程不需要 include im2d。

if(NOT DEFINED TARGET_PLATFORM)
    message(FATAL_ERROR "TARGET_PLATFORM not defined!（顶层 CMakeLists.txt 应已自动判定）")
endif()

set(RGA_ROOT "${PROJECT_SOURCE_DIR}/install/${TARGET_PLATFORM}")

find_path(RGA_INCLUDE_DIR
    NAMES rockchip/im2d.h
    HINTS ${RGA_ROOT}/include
    NO_DEFAULT_PATH
)

find_library(RGA_LIBRARY
    NAMES rga
    HINTS ${RGA_ROOT}/lib
    NO_DEFAULT_PATH
)

if(NOT RGA_INCLUDE_DIR OR NOT RGA_LIBRARY)
    message(FATAL_ERROR
        "RGA for platform [${TARGET_PLATFORM}] NOT FOUND!\n"
        "  Search path: ${RGA_ROOT}\n"
        "  期望：${RGA_ROOT}/include/rockchip/im2d.h 与 ${RGA_ROOT}/lib/librga.so\n"
        "  若只是头文件缺失（库存在），从 3rdparty/${TARGET_PLATFORM}/librga-*/include/\n"
        "  把 im2d*.h/.hpp、rga.h、RgaApi.h 拷到 ${RGA_ROOT}/include/rockchip/ 再 configure。")
endif()

# 0 字节占位头文件守卫（见文件头注释的坑）
file(SIZE "${RGA_INCLUDE_DIR}/rockchip/im2d.h" RGA_IM2D_HDR_SIZE)
if(RGA_IM2D_HDR_SIZE LESS 200)
    message(FATAL_ERROR
        "${RGA_INCLUDE_DIR}/rockchip/im2d.h 只有 ${RGA_IM2D_HDR_SIZE} 字节 —— 这不是真头文件，\n"
        "是拷贝 SDK 时留下的占位空文件。请从 3rdparty/${TARGET_PLATFORM}/librga-*/include/\n"
        "覆盖 install/${TARGET_PLATFORM}/include/rockchip/ 下的 RGA 头文件。")
endif()

set(RGA_INCLUDE_DIRS ${RGA_INCLUDE_DIR})
set(RGA_LIBRARIES ${RGA_LIBRARY})

include(FindPackageHandleStandardArgs)
# 名字必须是 RGA（与 find_package(RGA) 一致），否则 FPHSA 会报
# "package name (Rga) does not match the calling package (RGA)" 的 dev 警告
find_package_handle_standard_args(RGA
    REQUIRED_VARS RGA_INCLUDE_DIRS RGA_LIBRARIES
)

mark_as_advanced(RGA_INCLUDE_DIR RGA_LIBRARY)
