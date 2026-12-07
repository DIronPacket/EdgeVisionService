cmake_minimum_required(VERSION 3.16)
# 平台层总库，对外暴露抽象接口
add_library(platform_api INTERFACE)
target_include_directories(platform_api
INTERFACE
    ${PROJECT_SOURCE_DIR}/src/common
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

# 子模块开关
option(BUILD_SOURCE_MODULE "Build platform 采集模块" ON)
option(BUILD_DECODER_MODULE "Build platform 解码模块" ON)
option(BUILD_ENCODER_MODULE "Build platform 编码模块" ON)
# 推流模块：必须声明，否则新建构建目录时该开关默认假 → rtsp target 不加入 →
# pipeline 的 module_push / module_vi 拿不到 ZLM/FFmpeg 头路径而编译失败。
# 历史坑：旧 build/ 的 CMakeCache.txt 里手工设过 BUILD_RTSP_MODULE=ON，
# 把这个问题掩盖了很久；换构建目录（如 out/）必现。详见 docs/history/TESTLOG.md §5.18。
option(BUILD_RTSP_MODULE "Build platform 推流模块（ZLMediaKit）" ON)
# 硬件 2D 加速子库 `rga` 的开关在根 CMakeLists（BUILD_RGA）——这里不重复 option()，
# 重复声明会让"新建构建目录时的默认值"看起来有两个源头。

# ========== 采集模块：直接 add_subdirectory(capture)，不再套source层 ==========
if(BUILD_SOURCE_MODULE)
    add_subdirectory(capture)
    target_link_libraries(platform_api INTERFACE capture)
endif()

# 图像预处理模块
if(BUILD_DECODER_MODULE)
    add_subdirectory(decoder)
    target_link_libraries(platform_api INTERFACE decoder)
endif()

# 编解码模块
if(BUILD_ENCODER_MODULE)
    add_subdirectory(encoder)
    target_link_libraries(platform_api INTERFACE encoder)
endif()

# 推流模块
if(BUILD_RTSP_MODULE)
    add_subdirectory(rtsp)
    target_link_libraries(platform_api INTERFACE rtsp)
endif()

# ============================================================
# 硬件 2D 加速（`rga` 子库）
#   ★ **故意不挂进 platform_api**：platform_api 是 INTERFACE 库，挂进来就等于
#     所有链 platform_api 的进程（evs_comm / evs_upgrade …）都 DT_NEEDED
#     librga.so —— 与 frame_pool_api 拆库、FFmpeg/RKNN 走 PRIVATE 是同一条纪律
#     （HANDOFF §2.5 第 8 条，scripts/tests/run_t8_deps.sh 会检查）。
#   真正需要它的只有 pipeline_api（OSD 的 PiP + AI 的预处理），由
#   src/pipeline/CMakeLists.txt 自己 PRIVATE 链接。
#   ★ 无条件 add_subdirectory：BUILD_RGA=OFF 时子库内部编 null_rga.cpp
#     （ready()==false），target 一定存在 —— 这样链接语句与节点代码都不用加条件。
# ============================================================
add_subdirectory(rga)

# ============================================================
# V4L2 采集的「YUYV → NV12 + 缩放」也走硬件 2D（替代 sws_scale，2026-12-07）。
# capture 编成 .so，所以 librga_api 会成为它的 DT_NEEDED —— 只在 rk3588 上有意义
# （v4l2_capture.cpp 只在该平台参与编译），但 rga_api target 无条件存在
# （BUILD_RGA=OFF 时是空后端），链接语句因此不需要加平台条件。
# ★ 与上面"platform_api 不挂 rga"不矛盾：这里挂的是 **capture**；evs_comm /
#   evs_upgrade 不链 platform_api（见 src/main/*/CMakeLists.txt）→ 依旧干净。
# ============================================================
if(BUILD_SOURCE_MODULE)
    target_link_libraries(capture PRIVATE rga_api)
endif()

# ============================================================
# T13 验收：编解码适配器（平台工厂 + 编→解回环）
#   源码 scripts/tests/t13_adapters.cpp，由 scripts/tests/run_t13_adapters.sh 触发。
#   · 断言 CreateEncoder() / create_decoder() **有实现**（decoder 侧曾长期只有声明）；
#   · rk3588 上跑「编码 → 解码」回环，第一次真正执行 MppDecoder 那条路径；
#   · 非 rk3588 两份都是空后端 → 探针返回 1 → 脚本记 SKIP。
#   两个子库都开才编：关掉 encoder / decoder 就没有被测对象。
# ============================================================
if(BUILD_ENCODER_MODULE AND BUILD_DECODER_MODULE)
    add_executable(test_adapters
        ${PROJECT_SOURCE_DIR}/scripts/tests/t13_adapters.cpp
    )
    target_link_libraries(test_adapters PRIVATE encoder decoder frame_pool_api)
    message(STATUS "tests: test_adapters（T13 编解码适配器验收）已加入")
endif()

# ============================================================
# T14 验收：mp4 采集直通（只 demux + 转起始码）→ MPP 硬解回环
#   源码 scripts/tests/t14_demux_mpp.cpp，由 scripts/tests/run_t14_demux_mpp.sh 触发。
#   · 探针只 include platform/include 的抽象头（capture_factory.h /
#     encoded_packet_source.h / decoder_interface.h）→ 不碰 FFmpeg 头；
#   · 同时**回归旧路径**（FfmpegCapture::open + read_frame 软解）没被改坏 ——
#     这条是本次改动的第一约束（用户明确要求：原代码必须能运行）。
# ============================================================
if(BUILD_SOURCE_MODULE AND BUILD_DECODER_MODULE)
    add_executable(test_demux_mpp
        ${PROJECT_SOURCE_DIR}/scripts/tests/t14_demux_mpp.cpp
    )
    target_link_libraries(test_demux_mpp PRIVATE capture decoder frame_pool_api)
    message(STATUS "tests: test_demux_mpp（T14 mp4 demux → MPP 硬解）已加入")
endif()
