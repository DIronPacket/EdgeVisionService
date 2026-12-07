cmake_minimum_required(VERSION 3.16)
project(EdgeVisionService LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 14)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# ========== 调试信息：崩溃现场必需的编译选项 ==========
# 之前不指定 CMAKE_BUILD_TYPE 时 CMake 用「空 flags」（既无 -g 也无 -O）：
# 二进制虽 not stripped，但没有 DWARF，core dump 里只能看到地址，看不到
# 函数名 / 文件行号 / 局部变量 —— 崩溃定位直接断一半。
# 这里给默认 RelWithDebInfo（-O2 -g -DNDEBUG）：板端性能 + 可调试。
# 需要逐个变量查看时（-O2 会把局部变量放进寄存器、显示 <optimized out>）：
#   make BUILD=out-dbg CMAKE_FLAGS="-DCMAKE_BUILD_TYPE=Debug"
# 显式传入的 CMAKE_BUILD_TYPE 不会被覆盖。
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE "RelWithDebInfo" CACHE STRING
        "Build type: Debug/Release/RelWithDebInfo" FORCE)
    message(STATUS "CMAKE_BUILD_TYPE 未指定 → 默认 RelWithDebInfo（含 -g，便于 core 定位）")
endif()

# 帧指针：backtrace / gdb 靠 x29(FP) 串调用栈，-O2 默认会省略它
add_compile_options(-fno-omit-frame-pointer)

# ========== 默认开启：自研模块编译成动态库.so ==========
option(BUILD_SHARED_MODULE "Build self-written module as shared(.so) or static(.a)" ON)
if(BUILD_SHARED_MODULE)
    set(MODULE_LIB_TYPE SHARED CACHE INTERNAL "library type for our business module")
else()
    set(MODULE_LIB_TYPE STATIC CACHE INTERNAL "library type for our business module")
endif()

# ========== 预处理模块 OSD 是否启用 FreeType 矢量字体 ==========
# install/<平台> 里已备 freetype 2.10.1（include/freetype2 + libfreetype.so.6.17.1），
# 打开后 src/common/preprocess 的 freetype_glyph_source 参与编译，可渲染矢量字。
# 关闭时只用内置点阵字体（.evsfont），freetype 相关代码不参与编译 —— 默认 OFF
# 是为了让"没有 freetype 的平台/机器"依旧能构建（OSD 点阵路径功能完整）。
# 需要矢量字：cmake -DBUILD_FREETYPE_OSD=ON（make CMAKE_FLAGS="-DBUILD_FREETYPE_OSD=ON"）
option(BUILD_FREETYPE_OSD "Build OSD text overlay with FreeType (requires freetype headers/libs)" OFF)

# ========== 硬件 2D 加速后端（rk3588 的 RGA3；平台层 `rga` 子库） ==========
# 2026-12-07 起 RGA 不再属于某一个节点：`src/platform/rga/` 是平台层的通用模块，
#   OSD 的 PiP 搬移（crop_to_origin + blit）与 AI 的 NV12→RGB888（blit）共用它 ——
#   以前是 module_osd/osd_rga.cpp 与 module_ai/ai_preprocess.cpp 各封一份 pimpl。
#   换一家芯片（海思 TDE / 旧 RGA2）只需加一份 xxx_rga.cpp，节点代码不动。
# 它只承担"一次搬运 ≥ 几十 KB"的活：文本字形光栅化、半透明混合仍在 CPU
#   （每次 RGA 调用有 20~60 us 的 ioctl 往返，逐像素丢给 RGA 反而更慢，见 DESIGN_OSD.md）。
# 关闭（或非 rk3588）时 `rga` 子库编空实现（ready()==false），节点走各自的 CPU 回退，
#   节点代码里一句 #ifdef 都不用写。
# 回滚一条命令：cmake -DBUILD_RGA=OFF（或干脆让 rga_pip=false / 关 AI）。
option(BUILD_RGA "Use hardware 2D acceleration (Rockchip RGA) as platform rga backend" ON)
# 兼容旧名：老构建目录 / 脚本里的 -DBUILD_RGA_OSD=OFF 仍然生效（等价于 BUILD_RGA=OFF）
option(BUILD_RGA_OSD "（兼容名，已由 BUILD_RGA 取代；只认 OFF 语义）" ON)
if(NOT BUILD_RGA_OSD)
    set(BUILD_RGA OFF)
    message(STATUS "BUILD_RGA_OSD=OFF（兼容名）→ BUILD_RGA 强制关闭")
endif()

# ========== AI 检测节点是否链 RKNN（rk3588 only，默认 OFF） ==========
# OFF（默认）= 不 find_package(RKNN)、不链 librknnrt、不定义 EVS_ENABLE_RKNN：
#   AiNode 仍会编译进 pipeline_api（骨架 + 纯透传），产物与"没有 AI 节点"等价。
# ON = pipeline_api **PRIVATE** 链 rknnrt（头库都在 install/<平台>，见
#   cmake/FindRKNN.cmake）；依赖不会泄漏到 evs_comm / evs_upgrade
#   （与 frame_pool_api 拆库、OSD 的 librga 同一条纪律，见 HANDOFF §2.5 第 8 条）。
# 回滚一条命令：把本开关关掉重新 configure（或干脆 ai.enable=false）。
option(BUILD_AI_RKNN "AI detect node with RKNN runtime (rk3588 only)" OFF)


# 动态库必需PIC，静态库开启也兼容
set(CMAKE_POSITION_INDEPENDENT_CODE ON CACHE BOOL "Generate PIC code")

# ====================== 自动识别平台 ======================
if(DEFINED CMAKE_TOOLCHAIN_FILE)
    set(TARGET_PLATFORM "rk3588")
else()
    if(CMAKE_SYSTEM_PROCESSOR STREQUAL "x86_64")
        set(TARGET_PLATFORM "x86_64")
    elseif(CMAKE_SYSTEM_PROCESSOR STREQUAL "aarch64")
        set(TARGET_PLATFORM "rk3588")
    else()
        message(FATAL_ERROR "Unsupported native platform: ${CMAKE_SYSTEM_PROCESSOR}")
    endif()
endif()
message(STATUS "Auto detected TARGET_PLATFORM = ${TARGET_PLATFORM}")
message(STATUS "Self module library type: ${MODULE_LIB_TYPE}")

# 全局输出目录
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

# cmake模块路径
list(APPEND CMAKE_MODULE_PATH "${PROJECT_SOURCE_DIR}/cmake")

add_subdirectory(src)
