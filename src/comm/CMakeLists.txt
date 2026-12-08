# comm_api：通信对象库（udp / mqtt 两种后端 + 全局 CommManager）
#
# 产物：out/lib/libcomm_api.so
# 依赖：Threads（标准）、mosquitto（install/<平台>/lib/libmosquitto.so，已随仓库安装 2.0.22）
#
# 为什么不用 mosquittopp：C++ 包装类会强制继承 + 内部线程模型不透明；
# 直接用 C API 更好控制 Stop 顺序（disconnect → loop 退出 → destroy），代价是写 pimpl。
add_library(comm_api SHARED
    ${CMAKE_CURRENT_SOURCE_DIR}/comm_types.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/comm_base.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/udp_comm.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/mqtt_comm.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/comm_manager.cpp
    # 指令协议（信封 + 组件参数表 + 脚本生成物）。原先"未进 CMake"，
    # 2026-12-03 起随 evs_media 的 cmd 订阅一起进库 —— 协议层不链 pipeline，
    # 所以 libcomm_api.so 的 DT_NEEDED 不变（T8 仍会断言这一点）。
    ${CMAKE_CURRENT_SOURCE_DIR}/protocol/cmd_protocol.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/protocol/media_protocol.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/protocol/protocol_spec.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/protocol/media_protocol_gen.cpp
)

set_target_properties(comm_api PROPERTIES POSITION_INDEPENDENT_CODE ON)
set_target_properties(comm_api PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
)

# 头文件对使用方公开：上层只需 include "comm_manager.h" / "comm_types.h"
target_include_directories(comm_api PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/
    # 协议头单独一层目录 → 上层写 #include "cmd_protocol.h" / "media_protocol.h"，
    # 与 protocol/ 内部的相对 include（"media_protocol_gen.h"）两不冲突。
    ${CMAKE_CURRENT_SOURCE_DIR}/protocol/
)

# json.hpp 只在协议层的 .cpp 里出现（头文件只有 <cstdint>/<string>）→ PRIVATE 就够，
# 不必把这条头路径传染给 evs_comm / evs_upgrade。
# ★ 写 ../common 而不是 ${PROJECT_SOURCE_DIR}/src/common：本项目自己有 3rdparty 子工程
#   也调 project()，PROJECT_SOURCE_DIR 不保证等于仓库根。
target_include_directories(comm_api PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../common
)

find_package(Threads REQUIRED)
target_link_libraries(comm_api PUBLIC Threads::Threads)

find_package(Mosquitto REQUIRED)
target_include_directories(comm_api PRIVATE ${MOSQUITTO_INCLUDE_DIRS})
target_link_libraries(comm_api PUBLIC ${MOSQUITTO_LIBRARIES})
message(STATUS "comm_api: mosquitto ${MOSQUITTO_LIBRARIES} (${MOSQUITTO_INCLUDE_DIRS})")

target_compile_features(comm_api PUBLIC cxx_std_14)

# ---------------------------------------------------------------
# T6 验收：通信基类 / UDP / MQTT / CommManager（源码在 scripts/tests/，
# 由 scripts/tests/run_t6_comm.sh 触发）。
# 只跑本机回环：UDP 127.0.0.1 自收自发；MQTT 若 127.0.0.1:1883 没有 broker 则 SKIP。
# ---------------------------------------------------------------
add_executable(test_comm
    ${PROJECT_SOURCE_DIR}/scripts/tests/t6_comm.cpp
)
target_link_libraries(test_comm PRIVATE comm_api)

# ---------------------------------------------------------------
# T16 验收：媒体进程的三类控制命令（osd.enable / zoom.ratio / record.enable）
# （源码在 scripts/tests/t16_cmd.cpp，由 scripts/tests/run_t16_cmd.sh 触发）
#
# 为什么放在 comm/ 而不是 pipeline/：它同时要用 comm_api（协议解码 / patch 编译）
# 和 pipeline_api（VpssNode / RecordNode 的 hot_*）。本目录是后加入的子目录，
# 两个 target 都已存在 —— 反过来在 pipeline/CMakeLists.txt 里写 `comm_api`
# 会被当成裸库名（那时 target 还没定义），链接期才炸。
# 纯 CPU：不起线程、不碰 RGA / NPU、不读视频、不写录像文件。
# ---------------------------------------------------------------
add_executable(test_cmd
    ${PROJECT_SOURCE_DIR}/scripts/tests/t16_cmd.cpp
)
target_link_libraries(test_cmd PRIVATE comm_api pipeline_api)
