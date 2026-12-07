# ★ target 名必须叫 rga_api（产物 librga_api.so），**不能**叫 rga：
#   厂商的库正好是 librga.so，同名产物 out/lib/librga.so 会把 DT_NEEDED 里的
#   "librga.so" 解析到自己身上 → 链接期报一堆 undefined reference 到 imcrop/improcess
#   （2026-12-07 首次改名实测踩到）。目录名仍叫 rga/，与 capture/decoder 一致。
set(TARGET_NAME rga_api)
add_library(${TARGET_NAME} ${MODULE_LIB_TYPE})

# ============================================================
# 硬件 2D 加速子库：**按平台二选一编译**（与 decoder / encoder 同一个手法）
#   · rk3588 且 BUILD_RGA=ON → rockchip_rga.cpp（rockchip/im2d.h + librga.so）
#   · 其他平台 / 开关关闭   → null_rga.cpp（ready()==false，上层走 CPU 回退）
# 两份 TU 各自提供 plat::CreateRga()，所以**同一时刻只有一份参与编译**，
# 不会出现重复符号；上层节点一句 #ifdef 都不用写。
#
# 新增一家芯片（如海思 TDE）= 本目录加 hisi_rga.cpp + 下面多一个 elseif 分支，
# 其余代码（rga_interface.h、所有 module_*）一行都不用改。
# ============================================================
if(TARGET_PLATFORM STREQUAL "rk3588" AND BUILD_RGA)
    find_package(RGA REQUIRED)
    target_sources(${TARGET_NAME} PRIVATE rockchip_rga.cpp)
    target_include_directories(${TARGET_NAME} PRIVATE ${RGA_INCLUDE_DIRS})
    target_link_libraries(${TARGET_NAME} PRIVATE ${RGA_LIBRARIES})
    message(STATUS "rga: Rockchip RGA (im2d) 后端已启用 —— ${RGA_LIBRARY}")
else()
    target_sources(${TARGET_NAME} PRIVATE null_rga.cpp)
    message(STATUS "rga: 空后端（platform=${TARGET_PLATFORM} BUILD_RGA=${BUILD_RGA}）—— 上层走 CPU 路径")
endif()

# 上层唯一可见的契约（纯虚接口 + RgaImage/RgaRect，不含任何厂商类型）
target_include_directories(${TARGET_NAME} PUBLIC
    ${PROJECT_SOURCE_DIR}/src/platform/include
)

# ---------------------------------------------------------------
# T12 验收：platform/rga 的像素级探针（源码在 scripts/tests/，由
# scripts/tests/run_t12_rga.sh 触发）。链接 rga_api（被测对象）+
# frame_pool_api（要真 dma-buf 才能验硬件路径）。
# 非 rk3588 上它也编：跑起来发现 ready()==false 就返回 1，脚本记 SKIP。
# ---------------------------------------------------------------
add_executable(test_rga
    ${PROJECT_SOURCE_DIR}/scripts/tests/t12_rga.cpp
)
target_link_libraries(test_rga PRIVATE ${TARGET_NAME} frame_pool_api)

