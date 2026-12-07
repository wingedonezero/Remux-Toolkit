# remux-toolkit: built by mk/gui.mk (./build.sh), which passes where our
# libraries and their headers are. Qt 6 is the host's.
cmake_minimum_required(VERSION 3.19)
project(remux-toolkit LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Widgets)
find_package(PkgConfig REQUIRED)

# our FFmpeg only (static): what our modules link of it (libavutil, for Chromaprint's FFT)
set(ENV{PKG_CONFIG_PATH} "${FFMPEG_PKGCONFIG}")
set(ENV{PKG_CONFIG_LIBDIR} "${FFMPEG_PKGCONFIG}")
unset(FF_FOUND CACHE)
pkg_check_modules(FF REQUIRED libavutil)

# A tool's page: its files in tools/<id>/, listed here, and one line in
# ToolPages.cpp.
add_executable(remux-toolkit
    main.cpp
    MainWindow.cpp MainWindow.h
    ToolPage.cpp ToolPage.h
    ToolPages.cpp ToolPages.h
    Worker.h
    tools/audio_comparison_analysis/AudioComparisonPage.cpp tools/audio_comparison_analysis/AudioComparisonPage.h
    tools/audio_comparison_analysis/PlotView.cpp tools/audio_comparison_analysis/PlotView.h
    tools/crc_tool/CrcToolPage.cpp tools/crc_tool/CrcToolPage.h
    tools/media_comparator/MediaComparatorPage.cpp tools/media_comparator/MediaComparatorPage.h
    tools/mkv_lossless_keeper/MkvLosslessKeeperPage.cpp tools/mkv_lossless_keeper/MkvLosslessKeeperPage.h
    tools/mkv_splitter/MkvSplitterPage.cpp tools/mkv_splitter/MkvSplitterPage.h
    tools/segment_replacer/SegmentReplacerPage.cpp tools/segment_replacer/SegmentReplacerPage.h
    tools/tmm_cleaner/TmmCleanerPage.cpp tools/tmm_cleaner/TmmCleanerPage.h
    tools/video_renamer/VideoRenamerPage.cpp tools/video_renamer/VideoRenamerPage.h)

# The window sees our modules' headers; it has no include path for FFmpeg or
# any other library.
target_include_directories(remux-toolkit PRIVATE ${SRC_INCLUDE} ${CMAKE_CURRENT_SOURCE_DIR})
# QT_NO_KEYWORDS: Qt must not turn the plain words emit, signals and slots into
# macros, which would rewrite any of our own headers that use them as names.
target_compile_definitions(remux-toolkit PRIVATE RTK_VERSION="${RTK_VERSION}" QT_NO_KEYWORDS)
separate_arguments(SANITIZE_FLAGS UNIX_COMMAND "${SANITIZE}")
target_compile_options(remux-toolkit PRIVATE -Wall -Wextra -Wconversion -Wshadow -Wnon-virtual-dtor -Werror ${SANITIZE_FLAGS})
# -rdynamic: function names for the crash handler's call stack
target_link_options(remux-toolkit PRIVATE ${SANITIZE_FLAGS} -rdynamic)
target_link_libraries(remux-toolkit PRIVATE Qt6::Widgets ${OUR_LIBS} ${FF_STATIC_LDFLAGS} pthread)
