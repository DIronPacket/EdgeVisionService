# 1. 编译为动态库 (SHARED)
#
# ★ 帧内存池的三个实现文件（MemManager/MemPool.cpp、MemManager/MemManager.cpp、
#   frame_mem.cpp）**不在这里**，它们编进下面的 frame_pool_api（第 9 段）。
#   原因：frame_mem.cpp 在 rk3588 上要用 MPP（mpp_buffer_*），过去放在 common_api
#   里会让 libcommon_api.so 对 librockchip_mpp.so 产生 DT_NEEDED —— 于是
#   evs_comm / evs_upgrade 这类根本不碰视频的进程，一启动也会把 MPP 库和它的
#   INIT_ARRAY 一起加载（板端表现为 log 里多一行
#   `mpp[.. ]: mpp_platform: client 12 driver is not ready!`）。
#   拆分后 common_api 只留「与硬件无关的公共设施」：崩溃处理、配置、预处理(OSD)。
#   头文件仍在本目录（MemManager/、frame_mem.h），include 写法不变。
add_library(common_api SHARED
    ${CMAKE_CURRENT_SOURCE_DIR}/crash/crash_handler.cpp  # 崩溃现场：信号处理 + 报告 + 触发 core
    ${CMAKE_CURRENT_SOURCE_DIR}/configmgr/node_config_manager.cpp
)

# ---------------------------------------------------------------------------
# 1b. osd_api —— OSD / 图像预处理（**唯一**依赖图形库的那一层）
#
# ★ 为什么要从 common_api 拆出来（2026-12-04）：
#   preprocess/ 里的 osd_renderer / freetype_glyph_source 在 BUILD_FREETYPE_OSD=ON
#   时对 libfreetype 有 DT_NEEDED。它们原本编在 common_api 里，而 common_api 被
#   evs_comm / evs_upgrade 直接链接 —— 结果**通信进程和升级进程凭空加载一个字体
#   解析器**（多一份 mmap + 多个 INIT_ARRAY，且它的崩溃会同时打挂三个进程）。
#   拆开后：common_api 只留崩溃处理 + 配置管理，与图形/硬件无关；
#   只有画 OSD 的 pipeline_api 才拉 osd_api。
#
# 与 frame_pool_api 的拆分是同一个教训（见下方第 9 段与 run_t8_deps.sh），
# 断言方式也一样：不靠人记，靠脚本查 DT_NEEDED。
# ---------------------------------------------------------------------------
add_library(osd_api SHARED
    ${CMAKE_CURRENT_SOURCE_DIR}/preprocess/frame_converter.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/preprocess/frame_drawer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/preprocess/glyph_source.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/preprocess/freetype_glyph_source.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/preprocess/osd_renderer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/preprocess/image_preprocessor.cpp
)

# 2. 动态库必须开启 PIC（位置无关代码）
set_target_properties(common_api osd_api PROPERTIES POSITION_INDEPENDENT_CODE ON)

# 3. 统一输出目录，方便其他模块找到 .so
set_target_properties(common_api osd_api PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
)

target_link_libraries(osd_api PUBLIC common_api)
target_compile_features(osd_api PUBLIC cxx_std_14)


# 4. 暴露头文件路径
#    ★ MemManager/ 与 profiler/ 仍留在列表里是**有意的**：frame_buffer.h / MemMeta.h /
#      block_profiler.h 这些类型定义被 preprocess 与 platform 的接口头用到，任何链
#      common_api 的目标都要能 include 到它们。但**实现**在 frame_pool_api ——
#      include 得到声明 ≠ 能链接：evs_comm / evs_upgrade 不允许使用帧内存池，
#      这条边界由 scripts/tests/run_t8_deps.sh 断言（不靠人记）。
target_include_directories(common_api PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/
    ${CMAKE_CURRENT_SOURCE_DIR}/MemManager/
    ${CMAKE_CURRENT_SOURCE_DIR}/configmgr/
    ${CMAKE_CURRENT_SOURCE_DIR}/crash/
    ${CMAKE_CURRENT_SOURCE_DIR}/profiler/
    ${CMAKE_CURRENT_SOURCE_DIR}/preprocess/
)

# 5. 链接线程库
find_package(Threads REQUIRED)
target_link_libraries(common_api PUBLIC Threads::Threads)

# 6. 设置 C++ 标准
target_compile_features(common_api PUBLIC cxx_std_14)

# 7. OSD 矢量字体（可选）：开关 BUILD_FREETYPE_OSD 定义在顶层 CMakeLists.txt，默认 OFF。
#    关闭时 preprocess 只用内置点阵字体（.evsfont），freetype 相关分支不参与编译；
#    开启后 osd_renderer 的 set_truetype_font() 才可能成功。
#    依赖走 cmake/FindFreeTypeOSD.cmake（只用 install/<平台>，与 FindRGA 同策略）：
#    系统只有运行库、没有头文件，别让 CMake 自带的 FindFreetype 在这里瞎猜。
#
#    ★ 只挂在 osd_api 上（PRIVATE）：这样 libcommon_api.so **没有** libfreetype 的
#      DT_NEEDED，evs_comm / evs_upgrade 启动时不再把它拉进来。
if(BUILD_FREETYPE_OSD)
    find_package(FreeTypeOSD REQUIRED)
    target_include_directories(osd_api PRIVATE ${FREETYPE_OSD_INCLUDE_DIR})
    target_compile_definitions(osd_api PRIVATE EVS_ENABLE_FREETYPE=1)
    target_link_libraries(osd_api PRIVATE FreeTypeOSD::FreeTypeOSD)
    message(STATUS "preprocess OSD: FreeType enabled (${FREETYPE_OSD_INCLUDE_DIR}) —— osd_api PRIVATE 链接")
else()
    message(STATUS "preprocess OSD: FreeType disabled (built-in bitmap font only)")
endif()

# 7b. osd_api 的头文件搜索路径与 common_api 一致（preprocess/ 里的头仍从原处 include）
target_include_directories(osd_api PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/
    ${CMAKE_CURRENT_SOURCE_DIR}/MemManager/
    ${CMAKE_CURRENT_SOURCE_DIR}/preprocess/
)

# ============================================================================
# 9. frame_pool_api —— 帧内存池（MemPool / MemManager / frame_mem）
#
# 库边界按「谁真的分配帧」划：
#   用到它的：pipeline_api（节点 getBlock/pushFrame）、evs_media（MemManager::MemInit）、
#             decoder（栈上 FrameBuffer fb 的析构要 FrameMemFree）
#   用不到它的：evs_comm / evs_upgrade —— 只链 common_api，启动时不再加载 MPP。
#
# 依赖方向是单向的：frame_pool_api → (Threads, 私有 MPP)，**不**反向依赖
# common_api（profiler 是 header-only；block_profiler.h 只用 MemBlock 的类型，
# 不调用它的非内联成员）。所以两个库之间没有环，链接顺序不敏感。
#
# 头文件不搬家：仍在 src/common/MemManager/ 与 src/common/frame_mem.h，
# 下面 PUBLIC 暴露同样的搜索路径，所有 `#include "MemPool.h"` 一行都不用改。
# ============================================================================
add_library(frame_pool_api ${MODULE_LIB_TYPE}
    ${CMAKE_CURRENT_SOURCE_DIR}/MemManager/MemPool.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/MemManager/MemManager.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/frame_mem.cpp   # 帧内存分配边界（rk3588: MPP DRM 缓冲；其他平台 new[]/delete[]）
)

set_target_properties(frame_pool_api PROPERTIES POSITION_INDEPENDENT_CODE ON)
set_target_properties(frame_pool_api PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
)

target_include_directories(frame_pool_api PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/
    ${CMAKE_CURRENT_SOURCE_DIR}/MemManager/
    ${CMAKE_CURRENT_SOURCE_DIR}/profiler/      # block_profiler.h / node_profiler.h（header-only）
)

target_compile_features(frame_pool_api PUBLIC cxx_std_14)
target_link_libraries(frame_pool_api PUBLIC Threads::Threads)

# 帧内存分配后端：
#   rk3588 → 打开 EVS_FRAME_MEM_MPP，FrameBuffer::Allocate() 拿到的是 MPP DRM 缓冲
#            （mpp_buffer_group_get_internal + mpp_buffer_get + mpp_buffer_get_ptr），
#            Release() 走 mpp_buffer_put。
#   其他平台 → 不开这个宏，frame_mem.cpp 退化成 new[]/delete[]，行为与改造前一致。
#
# ★ MPP 用 PRIVATE：它是 frame_pool_api 的实现细节，没人需要 include
#   rockchip/*.h（frame_mem.h 只声明 uint8_t*/void*）。DT_NEEDED 会落在
#   libframe_pool_api.so 上 —— 这正是"真正用 MPP 的那个库"，符合预期。
if(TARGET_PLATFORM STREQUAL "rk3588")
    find_package(MPP REQUIRED)
    target_compile_definitions(frame_pool_api PRIVATE EVS_FRAME_MEM_MPP=1)
    target_include_directories(frame_pool_api PRIVATE ${MPP_INCLUDE_DIRS})
    target_link_libraries(frame_pool_api PRIVATE ${MPP_LIBRARIES})
    message(STATUS "frame mem: MPP DRM buffer (${MPP_LIBRARY}) → frame_pool_api(PRIVATE)")
else()
    message(STATUS "frame mem: heap new[]/delete[] (EVS_FRAME_MEM_MPP off) → frame_pool_api")
endif()