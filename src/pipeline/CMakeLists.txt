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
    ${CMAKE_CURRENT_SOURCE_DIR}/module_osd/osd_ai_draw.cpp        # 叠加：ai 元素（M2-2）把检测结果画成框 + 标签（纯函数，可单测）
    ${CMAKE_CURRENT_SOURCE_DIR}/module_ai/module_ai.cpp           # AI：节点骨架（抽帧/提交/画框，P1 只有透传）
    ${CMAKE_CURRENT_SOURCE_DIR}/module_ai/ai_engine.cpp           # AI：进程级单例（全工程唯一 include rknn_api.h 的 TU）
    ${CMAKE_CURRENT_SOURCE_DIR}/module_ai/ai_postprocess.cpp      # AI：conf/class_filter + 按类 NMS（纯 C++14，可单测）
    ${CMAKE_CURRENT_SOURCE_DIR}/module_ai/ai_track.cpp           # AI：跟踪补帧（IOU 关联 + 外推，纯 C++14，可单测）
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
    ${CMAKE_CURRENT_SOURCE_DIR}/module_ai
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
# 硬件 2D 加速（RGA / TDE / …）
#   2026-12-07 起 RGA 不再属于某个节点：实现已收敛到 platform 层的 `rga` 子库
#   （src/platform/rga/，接口 = src/platform/include/rga_interface.h）。
#   OSD 的 PiP（crop_to_origin + blit）与 AI 的 NV12→RGB888（blit）都只用
#   plat::RgaInterface，本文件里不再出现 im2d / EVS_ENABLE_RGA。
#   PRIVATE：上层进程（evs_media）既不 include 也不直接链 RGA；而且 rga 子库
#   **没有**挂进 platform_api，所以 evs_comm / evs_upgrade 不会被 DT_NEEDED
#   librga.so（HANDOFF §2.5 第 8 条，scripts/tests/run_t8_deps.sh 会查）。
#   非 rk3588 / BUILD_RGA=OFF 时 `rga` 子库编的是空实现（ready()==false），
#   节点自动走各自的 CPU 回退 —— 这里不需要任何条件分支。
#   （target 名是 rga_api：产物 librga_api.so，避免与厂商的 librga.so 撞名）
# ==========================================
target_link_libraries(${TARGET_NAME} PRIVATE rga_api)

# ---------------------------------------------------------------
# AI 检测节点的 NPU 通路（RKNN）
#   PRIVATE：RKNN 是 module_ai 的实现细节，ai_engine.h 用 pimpl，头文件不暴露
#   rknn 类型；上层进程（evs_media）既不用 include 也不用直接链 rknnrt。
#   只在 rk3588 且 BUILD_AI_RKNN=ON 时启用 —— 否则同一份代码走"骨架透传"
#   分支，靠 EVS_ENABLE_RKNN 宏切换，所以两种构建都不会缺符号。
#   为什么放在 pipeline_api 而不是 common_api：与 RGA / MPP 同一条纪律
#   （HANDOFF §2.5 第 8 条）—— 一旦 common_api DT_NEEDED librknnrt，
#   不跑 AI 的 evs_comm / evs_upgrade 也会跟着加载它。
# ---------------------------------------------------------------
if(TARGET_PLATFORM STREQUAL "rk3588" AND BUILD_AI_RKNN)
    find_package(RKNN REQUIRED)
    target_include_directories(${TARGET_NAME} PRIVATE ${RKNN_INCLUDE_DIRS})
    target_link_libraries(${TARGET_NAME} PRIVATE ${RKNN_LIBRARIES})
    target_compile_definitions(${TARGET_NAME} PRIVATE EVS_ENABLE_RKNN=1)
    message(STATUS "AI: RKNN enabled (${RKNN_LIBRARY}) —— pipeline_api PRIVATE 链接")
else()
    message(STATUS "AI: RKNN disabled（platform=${TARGET_PLATFORM} BUILD_AI_RKNN=${BUILD_AI_RKNN}）—— AiNode 只有骨架透传")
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

# ---------------------------------------------------------------
# T11 验收：AiNode 的配置解析 / RgbToY / DrawBoxes / 抽帧调度（P4）
# （源码在 scripts/tests/t11_ai.cpp，由 scripts/tests/run_t11_ai.sh 触发）。
# 纯 CPU：不装载模型、不碰 NPU/RGA、不读视频文件；与 test_osd 同一思路 ——
# 链接 pipeline_api 复用**同一份** ParseConfig / DrawBoxes / ShouldSubmit 实现，
# 而不是在测试里复制一遍逻辑（复制出来的断言只证明测试自己是对的）。
# ---------------------------------------------------------------
add_executable(test_ai
    ${PROJECT_SOURCE_DIR}/scripts/tests/t11_ai.cpp
)
target_link_libraries(test_ai PRIVATE pipeline_api)

# ---------------------------------------------------------------
# T15 验收：VpssNode 的电子变倍 ROI（`ZoomRoi`，纯函数）
# （源码在 scripts/tests/t15_vpss.cpp，由 scripts/tests/run_t15_vpss.sh 触发）
# 纯 CPU：不建节点、不碰 RGA、不读视频 —— 断言的是「4:2:0 偶数对齐 / 帧内夹紧 /
# ≥2x2」这三条 RGA Precheck 约束，违反任一条都会让整帧 blit 失败。
# ---------------------------------------------------------------
add_executable(test_vpss
    ${PROJECT_SOURCE_DIR}/scripts/tests/t15_vpss.cpp
)
target_link_libraries(test_vpss PRIVATE pipeline_api)
