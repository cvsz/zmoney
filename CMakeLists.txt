cmake_minimum_required(VERSION 3.20)
project(thai_video_renderer LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(FFMPEG_ROOT "" CACHE PATH "Root directory of FFmpeg SDK (Windows)")
set(FFMPEG_COMPONENTS avformat avcodec avutil swscale swresample)

find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(PC_FFMPEG QUIET IMPORTED_TARGET
        libavformat libavcodec libavutil libswscale libswresample)
    pkg_check_modules(PC_TEXT QUIET IMPORTED_TARGET freetype2 harfbuzz)
endif()

if(TARGET PkgConfig::PC_TEXT)
    add_library(TextEngine::TextEngine ALIAS PkgConfig::PC_TEXT)
else()
    find_package(Freetype REQUIRED)
    find_package(harfbuzz CONFIG REQUIRED)
    add_library(TextEngine::TextEngine INTERFACE IMPORTED)
    target_link_libraries(TextEngine::TextEngine INTERFACE Freetype::Freetype harfbuzz::harfbuzz)
endif()

if(TARGET PkgConfig::PC_FFMPEG)
    add_library(FFmpeg::FFmpeg ALIAS PkgConfig::PC_FFMPEG)
else()
    set(_FFMPEG_HINTS ${FFMPEG_ROOT} "$ENV{FFMPEG_ROOT}" "C:/ffmpeg" "/usr/local" "/usr")
    find_path(FFMPEG_INCLUDE_DIR NAMES libavcodec/avcodec.h HINTS ${_FFMPEG_HINTS} PATH_SUFFIXES include)
    set(_FFMPEG_LIBS "")
    foreach(_comp IN LISTS FFMPEG_COMPONENTS)
        find_library(FFMPEG_${_comp}_LIBRARY NAMES ${_comp} lib${_comp} HINTS ${_FFMPEG_HINTS} PATH_SUFFIXES lib lib/x64 bin)
        if(NOT FFMPEG_${_comp}_LIBRARY)
            message(FATAL_ERROR "Missing FFmpeg library: ${_comp}")
        endif()
        list(APPEND _FFMPEG_LIBS "${FFMPEG_${_comp}_LIBRARY}")
    endforeach()
    add_library(FFmpeg::FFmpeg INTERFACE IMPORTED)
    target_include_directories(FFmpeg::FFmpeg INTERFACE "${FFMPEG_INCLUDE_DIR}")
    target_link_libraries(FFmpeg::FFmpeg INTERFACE ${_FFMPEG_LIBS})
    if(WIN32)
        target_link_libraries(FFmpeg::FFmpeg INTERFACE ws2_32 bcrypt secur32)
    endif()
endif()

find_package(ICU REQUIRED COMPONENTS uc)
find_package(nlohmann_json 3.11 QUIET)
if(NOT nlohmann_json_FOUND)
    include(FetchContent)
    FetchContent_Declare(
        nlohmann_json
        URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
    )
    FetchContent_MakeAvailable(nlohmann_json)
endif()

add_executable(render_thai_video src/main.cpp)
target_include_directories(render_thai_video PRIVATE src)
target_link_libraries(render_thai_video PRIVATE
    FFmpeg::FFmpeg
    TextEngine::TextEngine
    ICU::uc
    nlohmann_json::nlohmann_json
)

if(MSVC)
    target_compile_options(render_thai_video PRIVATE /O2 /W4 /arch:AVX2 /utf-8)
else()
    target_compile_options(render_thai_video PRIVATE -O3 -Wall -Wextra -Wpedantic)
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
        target_compile_options(render_thai_video PRIVATE -mavx2)
    endif()
endif()
