set(TARGET_NAME encoder)
add_library(${TARGET_NAME} ${MODULE_LIB_TYPE})

target_sources(${TARGET_NAME} PRIVATE
    # $<$<STREQUAL:${TARGET_PLATFORM},x86_64>:ffmpeg_encoder.cpp>   ← 旧实现，签名与
    #   EncoderInterface/FrameBuffer 已对不上（见 null_encoder.cpp 顶部说明），复活属独立任务
    $<$<STREQUAL:${TARGET_PLATFORM},rk3588>:rk_mpp_encoder.cpp>
    # 非 rk3588：空后端。两份 TU 各自提供 CreateEncoder()，同一时刻只有一份参与编译，
    # 上层（module_push）只 include encoder_interface.h，一句 #ifdef 都不用写。
    $<$<NOT:$<STREQUAL:${TARGET_PLATFORM},rk3588>>:null_encoder.cpp>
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

if(TARGET_PLATFORM STREQUAL "rk3588")
    find_package(MPP REQUIRED)
    target_include_directories(${TARGET_NAME} PRIVATE ${MPP_INCLUDE_DIRS})
    target_link_libraries(${TARGET_NAME} PRIVATE ${MPP_LIBRARIES})
endif()
