# FindFreeTypeOSD.cmake
# FreeType 2 —— OSD 矢量字体（ttf/otf）用的字形来源，编译开关 BUILD_FREETYPE_OSD（默认 OFF）。
#
# 与 FindRGA / FindFFMPEG / FindZLMediaKit / FindMosquitto 同一策略：
#   只用 install/<平台>，NO_DEFAULT_PATH，找不到就在 configure 阶段明确失败。
# 为什么不用 CMake 自带的 FindFreetype：它只搜系统路径，本机系统只装了运行库
#   （/usr/lib/aarch64-linux-gnu/libfreetype.so.6）却**没有头文件** → 会报
#   "Could NOT find Freetype (missing: FREETYPE_LIBRARY FREETYPE_INCLUDE_DIRS)"，
#   而 install/<平台> 里两样都有（头在 include/freetype2、共享库在 lib）。
#   同一份头文件配另一份 .so 是典型的"编得动、跑起来字形错乱"来源，故锁死单一路径。
#
# 提供导入目标：FreeTypeOSD::FreeTypeOSD
#   消费方：common_api（preprocess/freetype_glyph_source.cpp），PRIVATE 宏 + PUBLIC 链接。

if(NOT DEFINED TARGET_PLATFORM)
    message(FATAL_ERROR "TARGET_PLATFORM not defined!（顶层 CMakeLists.txt 应已自动判定）")
endif()

set(FREETYPE_OSD_ROOT "${PROJECT_SOURCE_DIR}/install/${TARGET_PLATFORM}")

# 注意找的是 freetype2/ft2build.h：源码里写 #include <ft2build.h>，
# 所以 INTERFACE_INCLUDE_DIRECTORIES 必须同时给 include 与 include/freetype2
# （ft2build.h 内部用 <freetype/config/ftheader.h> 引兄弟目录）。
find_path(FREETYPE_OSD_INCLUDE_DIR
    NAMES freetype2/ft2build.h
    HINTS ${FREETYPE_OSD_ROOT}/include
    NO_DEFAULT_PATH
)

find_library(FREETYPE_OSD_LIBRARY
    NAMES freetype
    HINTS ${FREETYPE_OSD_ROOT}/lib
    NO_DEFAULT_PATH
)

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(FreeTypeOSD
    REQUIRED_VARS FREETYPE_OSD_LIBRARY FREETYPE_OSD_INCLUDE_DIR
)

if(FreeTypeOSD_FOUND AND NOT TARGET FreeTypeOSD::FreeTypeOSD)
    add_library(FreeTypeOSD::FreeTypeOSD UNKNOWN IMPORTED)
    set_target_properties(FreeTypeOSD::FreeTypeOSD PROPERTIES
        IMPORTED_LOCATION             "${FREETYPE_OSD_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${FREETYPE_OSD_INCLUDE_DIR}/freetype2;${FREETYPE_OSD_INCLUDE_DIR}"
    )
endif()

mark_as_advanced(FREETYPE_OSD_INCLUDE_DIR FREETYPE_OSD_LIBRARY)
