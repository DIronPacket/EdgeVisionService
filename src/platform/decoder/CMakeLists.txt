set(TARGET_NAME decoder)
add_library(${TARGET_NAME} ${MODULE_LIB_TYPE})

target_sources(${TARGET_NAME} PRIVATE
    # $<$<STREQUAL:${TARGET_PLATFORM},x86_64>:ffmpeg_decoder.cpp>   ← 旧实现，仍引用
    #   FrameBuffer 已删除的字段（fb.linesize / fb.pixel_fmt），改造成可用软解属独立任务
    $<$<STREQUAL:${TARGET_PLATFORM},rk3588>:rk_mpp_decoder.cpp>
    # 非 rk3588：空后端。两份 TU 各自提供 create_decoder()，同一时刻只有一份参与编译。
    $<$<NOT:$<STREQUAL:${TARGET_PLATFORM},rk3588>>:null_decoder.cpp>
)

target_include_directories(${TARGET_NAME}
PUBLIC
    ${PROJECT_SOURCE_DIR}/src/platform/include
    ${PROJECT_SOURCE_DIR}/src/common
    ${CMAKE_CURRENT_SOURCE_DIR}
)

if(TARGET_PLATFORM STREQUAL "x86_64")
    find_package(FFMPEG REQUIRED)
    target_include_directories(${TARGET_NAME} PRIVATE ${FFMPEG_INCLUDE_DIRS})
    target_link_libraries(${TARGET_NAME} PRIVATE ${FFMPEG_LIBRARIES})
endif()

# 解码器在栈上构造 FrameBuffer（ffmpeg_decoder.cpp:62 / rk_mpp_decoder.cpp:104），
# 析构会调 pool::FrameMemFree —— 该符号在 frame_pool_api 里（不在 common_api）。
target_link_libraries(${TARGET_NAME} PRIVATE frame_pool_api)

if(TARGET_PLATFORM STREQUAL "rk3588")
    find_package(MPP REQUIRED)
    target_include_directories(${TARGET_NAME} PRIVATE ${MPP_INCLUDE_DIRS})
    target_link_libraries(${TARGET_NAME} PRIVATE ${MPP_LIBRARIES})
endif()
