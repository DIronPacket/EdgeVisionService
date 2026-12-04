set(TARGET_NAME pipeline_api)
add_library(${TARGET_NAME} ${MODULE_LIB_TYPE})

target_sources(${TARGET_NAME} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/pipeline_node.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/node_factory.cpp        # T5：type -> 节点对象
    ${CMAKE_CURRENT_SOURCE_DIR}/pipeline_builder.cpp    # T5：PipelineDesc -> 已连线链路
    ${CMAKE_CURRENT_SOURCE_DIR}/module_push/module_push.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/module_vi/module_vi.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/module_print/module_print.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/module_vpss/module_vpss.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/module_record/mp4_muxer.cpp       # 录制：fMP4 封装（唯一碰 libav* 的地方）
    ${CMAKE_CURRENT_SOURCE_DIR}/module_record/module_record.cpp   # 录制：按关键帧分段 + 保留策略 + 磁盘/内存水位
    ${CMAKE_CURRENT_SOURCE_DIR}/module_osd/module_osd.cpp         # 叠加：JSON 声明式 box/text/crosshair/track/pip
    ${CMAKE_CURRENT_SOURCE_DIR}/module_osd/osd_params.cpp         # 叠加：参数对象（解析/校验 + 热更 + 关机回写 config）
    ${CMAKE_CURRENT_SOURCE_DIR}/module_osd/osd_rga.cpp            # 叠加：PiP 的 RGA 两段式（pimpl，im2d 只在这个 TU 里）
)

# 如果是动态库，开启 PIC
set_target_properties(${TARGET_NAME} PROPERTIES POSITION_INDEPENDENT_CODE ON)

target_include_directories(${TARGET_NAME}
PUBLIC
    ${PROJECT_SOURCE_DIR}/src/pipeline
    ${PROJECT_SOURCE_DIR}/src/common
    ${PROJECT_SOURCE_DIR}/src/common/MemManager
    ${PROJECT_SOURCE_DIR}/src/common/profiler
    ${PROJECT_SOURCE_DIR}/src/common/preprocess   # pre::ImagePreprocessor（VpssNode 用）
    ${CMAKE_CURRENT_SOURCE_DIR}/
    ${CMAKE_CURRENT_SOURCE_DIR}/module_push
    ${CMAKE_CURRENT_SOURCE_DIR}/module_vi
    ${CMAKE_CURRENT_SOURCE_DIR}/module_print
    ${CMAKE_CURRENT_SOURCE_DIR}/module_vpss
    ${CMAKE_CURRENT_SOURCE_DIR}/module_record
    ${CMAKE_CURRENT_SOURCE_DIR}/module_osd
)

# ==========================================
# 录制节点需要 FFmpeg 的 MP4 封装（libavformat/avcodec/avutil）
#   PRIVATE：对外头文件不暴露 FFmpeg 类型（mp4_muxer.h 用 pimpl），
#   上层进程（evs_media）不需要 include 或链接 FFmpeg。
#   运行期仍需能加载 libav*：LD_LIBRARY_PATH 已含 install/<platform>/lib
#   （scripts/deploy/evs-media.service 与 make run-* 都设置了）。
# ==========================================
find_package(FFMPEG REQUIRED)
target_include_directories(${TARGET_NAME} PRIVATE ${FFMPEG_INCLUDE_DIRS})
target_link_libraries(${TARGET_NAME} PRIVATE ${FFMPEG_LIBRARIES})

# ==========================================
# 【核心修改】链接平台层总库
# ==========================================
target_link_libraries(${TARGET_NAME} 
    PUBLIC 
    common_api      # T5：pipeline_builder 读 NodeConfigManager（符号 + configmgr 头路径）
    osd_api         # OSD/预处理（OsdRenderer / GlyphSource / ImagePreprocessor）；
                    # 单独成库是为了不让 comm/upgrade 跟着加载 FreeType（见 src/common/CMakeLists.txt 1b）
    frame_pool_api  # 节点热路径：MemQueue::getBlock/pushFrame、FrameBuffer::Allocate（模块里编进去的）
    platform_api    # <--- 直接链接你之前定义的平台总库
)

# ==========================================
# OSD 节点的硬件 2D 通路（RGA）
#   PRIVATE：RGA 是 module_osd 的实现细节，osd_rga.h 用 pimpl，头文件不暴露 im2d 类型；
#   上层进程（evs_media）既不用 include 也不用直接链 RGA。
#   只在 rk3588 且 BUILD_RGA_OSD=ON 时启用 —— 其他平台走同一份代码的 CPU 分支，
#   靠 EVS_ENABLE_RGA 宏切换，所以两个平台都不会出现"缺符号"。
#   为什么放在 pipeline_api 而不是 common_api：common_api 是与硬件无关的公共设施，
#   一旦让它 DT_NEEDED librga，evs_comm / evs_upgrade 这些不画图的进程也会加载它
#   （与 frame_pool_api 拆库同一个教训，见 run_t8_deps.sh）。
# ==========================================
if(TARGET_PLATFORM STREQUAL "rk3588" AND BUILD_RGA_OSD)
    find_package(RGA REQUIRED)
    target_include_directories(${TARGET_NAME} PRIVATE ${RGA_INCLUDE_DIRS})
    target_link_libraries(${TARGET_NAME} PRIVATE ${RGA_LIBRARIES})
    target_compile_definitions(${TARGET_NAME} PRIVATE EVS_ENABLE_RGA=1)
    message(STATUS "OSD: RGA enabled (${RGA_LIBRARY}) —— pipeline_api PRIVATE 链接")
else()
    message(STATUS "OSD: RGA disabled（platform=${TARGET_PLATFORM} BUILD_RGA_OSD=${BUILD_RGA_OSD}）—— 走 CPU 路径")
endif()

# ---------------------------------------------------------------
# T9 验收：OsdNode 的配置解析 / 校验（源码在 scripts/tests/，
# 由 scripts/tests/run_t9_osd.sh 触发）。
# 纯 JSON → 结构体：不起线程、不碰硬件、不需要字体文件。
# 链接 pipeline_api 是为了复用同一个 OsdNode::ParseConfig 实现（不是复制一份逻辑）。
# ---------------------------------------------------------------
add_executable(test_osd
    ${PROJECT_SOURCE_DIR}/scripts/tests/t9_osd.cpp
)
target_link_libraries(test_osd PRIVATE pipeline_api)
