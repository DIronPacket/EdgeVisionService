# FindRKNN.cmake
# Rockchip RKNN runtime（NPU 推理，rknntoolkit2 的板端库）。
#   头文件：rknn_api.h（v2.3.0 才有本项目用的 rknn_create_mem / rknn_set_io_mem）
#   库：    librknnrt.so（系统 /usr/lib 也有一份，但版本可能与头不匹配）
#
# 为什么走 NO_DEFAULT_PATH：系统里那份 librknnrt 会随镜像升级，而头文件是本仓库
# 从 3rdparty 拷进来锁死版本的。"头新库旧 / 头旧库新"的表现是**编译通过、
# 运行期乱参甚至段错误**（DESIGN_AI §8 坑 2），所以只认 install/<平台>，
# 找不到就在 configure 阶段失败（与 FindRGA / FindFFMPEG 同一策略）。
#
# ★ 版本自检做在运行期而不是这里：AiEngine::init 会 rknn_query(RKNN_QUERY_SDK_VERSION)
#   把 api_version / drv_version 打进启动日志（宏能查编译期，查不了 .so）。
#
# 消费方：pipeline_api（module_ai/ai_engine.cpp），**PRIVATE** 链接 ——
#   上层进程不需要 include rknn，也不会因此 DT_NEEDED librknnrt。

if(NOT DEFINED TARGET_PLATFORM)
    message(FATAL_ERROR "TARGET_PLATFORM not defined!（顶层 CMakeLists.txt 应已自动判定）")
endif()

set(RKNN_ROOT "${PROJECT_SOURCE_DIR}/install/${TARGET_PLATFORM}")

find_path(RKNN_INCLUDE_DIR
    NAMES rknn_api.h
    HINTS ${RKNN_ROOT}/include ${RKNN_ROOT}/include/rknn
    NO_DEFAULT_PATH
)

find_library(RKNN_LIBRARY
    NAMES rknnrt
    HINTS ${RKNN_ROOT}/lib
    NO_DEFAULT_PATH
)

if(NOT RKNN_INCLUDE_DIR OR NOT RKNN_LIBRARY)
    message(FATAL_ERROR
        "RKNN for platform [${TARGET_PLATFORM}] NOT FOUND!\n"
        "  Search path: ${RKNN_ROOT}\n"
        "  期望：${RKNN_ROOT}/include/rknn/rknn_api.h 与 ${RKNN_ROOT}/lib/librknnrt.so\n"
        "  （头必须与库同版本，锁 rknn-toolkit2 / rknn_model_zoo 的 v2.3.0；\n"
        "   文件来自 3rdparty/${TARGET_PLATFORM}/… 拷到 install 即可）,\n"
        "  或者直接保持 -DBUILD_AI_RKNN=OFF（AiNode 走骨架透传，不链 NPU）。")
endif()

# 0 字节占位头文件守卫（与 FindRGA 同一个坑：只拷了 .so 没拷头）
file(SIZE "${RKNN_INCLUDE_DIR}/rknn_api.h" RKNN_API_HDR_SIZE)
if(RKNN_API_HDR_SIZE LESS 4096)
    message(FATAL_ERROR
        "${RKNN_INCLUDE_DIR}/rknn_api.h 只有 ${RKNN_API_HDR_SIZE} 字节 —— 这不是真头文件，\n"
        "是拷贝 SDK 时留下的占位空文件。真头约 35 KB（v2.3.0），从 3rdparty 拷过来覆盖。")
endif()

set(RKNN_INCLUDE_DIRS ${RKNN_INCLUDE_DIR})
set(RKNN_LIBRARIES ${RKNN_LIBRARY})

include(FindPackageHandleStandardArgs)
# 名字必须是 RKNN（与 find_package(RKNN) 一致），否则 FPHSA 会报
# "package name (Rknn) does not match the calling package (RKNN)" 的 dev 警告
find_package_handle_standard_args(RKNN
    REQUIRED_VARS RKNN_INCLUDE_DIRS RKNN_LIBRARIES
)

mark_as_advanced(RKNN_INCLUDE_DIR RKNN_LIBRARY)
