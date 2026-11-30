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
    frame_pool_api  # 节点热路径：MemQueue::getBlock/pushFrame、FrameBuffer::Allocate（模块里编进去的）
    platform_api    # <--- 直接链接你之前定义的平台总库
)