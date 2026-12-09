cmake_minimum_required(VERSION 3.20)
project(thai_video_renderer LANGUAGES CXX)

include(CTest)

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
find_package(Threads REQUIRED)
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

add_executable(audio_quality_cli src/audio_quality_cli.cpp)
target_include_directories(audio_quality_cli PRIVATE src)
target_link_libraries(audio_quality_cli PRIVATE nlohmann_json::nlohmann_json)

add_executable(tts_adapter src/tts_adapter.cpp)
target_include_directories(tts_adapter PRIVATE src)
target_link_libraries(tts_adapter PRIVATE nlohmann_json::nlohmann_json Threads::Threads)

add_executable(image_luma_cli src/image_luma_cli.cpp)
target_include_directories(image_luma_cli PRIVATE src)
target_link_libraries(image_luma_cli PRIVATE FFmpeg::FFmpeg nlohmann_json::nlohmann_json Threads::Threads)

add_executable(media_qa_cli src/media_qa_cli.cpp)
target_include_directories(media_qa_cli PRIVATE src)
target_link_libraries(media_qa_cli PRIVATE FFmpeg::FFmpeg nlohmann_json::nlohmann_json Threads::Threads)

add_executable(queue_jobs_cli src/queue_jobs_cli.cpp)
target_include_directories(queue_jobs_cli PRIVATE src)
target_link_libraries(queue_jobs_cli PRIVATE nlohmann_json::nlohmann_json)

add_executable(media_pipeline_cli src/media_pipeline_cli.cpp)
target_include_directories(media_pipeline_cli PRIVATE src)
target_link_libraries(media_pipeline_cli PRIVATE Threads::Threads)

find_package(CURL 7.85 REQUIRED)
find_package(LibXml2 REQUIRED)

add_executable(product_media_cli src/product_media_cli.cpp)
target_include_directories(product_media_cli PRIVATE src)
target_link_libraries(product_media_cli PRIVATE FFmpeg::FFmpeg CURL::libcurl LibXml2::LibXml2 nlohmann_json::nlohmann_json)

if(BUILD_TESTING)
    add_executable(test_audio_quality tests/cpp/test_audio_quality.cpp)
    target_include_directories(test_audio_quality PRIVATE src)
    target_link_libraries(test_audio_quality PRIVATE nlohmann_json::nlohmann_json)
    add_test(NAME audio_quality_validation COMMAND test_audio_quality)

    add_executable(test_tts_adapter tests/cpp/test_tts_adapter.cpp)
    target_include_directories(test_tts_adapter PRIVATE src)
    target_link_libraries(test_tts_adapter PRIVATE nlohmann_json::nlohmann_json)
    add_test(NAME tts_adapter_job_planning COMMAND test_tts_adapter)

    add_executable(test_image_luma tests/cpp/test_image_luma.cpp)
    target_include_directories(test_image_luma PRIVATE src)
    target_link_libraries(test_image_luma PRIVATE FFmpeg::FFmpeg)
    add_test(NAME image_luma_calculation COMMAND test_image_luma)

    add_executable(test_media_quality tests/cpp/test_media_quality.cpp)
    target_include_directories(test_media_quality PRIVATE src)
    add_test(NAME media_quality_validation COMMAND test_media_quality)

    add_executable(test_render_settings tests/cpp/test_render_settings.cpp)
    target_include_directories(test_render_settings PRIVATE src)
    add_test(NAME render_defaults_to_cpu COMMAND test_render_settings)

    add_executable(test_render_manifest tests/cpp/test_render_manifest.cpp)
    target_include_directories(test_render_manifest PRIVATE src)
    target_link_libraries(test_render_manifest PRIVATE FFmpeg::FFmpeg nlohmann_json::nlohmann_json)
    add_test(NAME render_manifest_generation COMMAND test_render_manifest)

    add_executable(test_queue_jobs tests/cpp/test_queue_jobs.cpp)
    target_include_directories(test_queue_jobs PRIVATE src)
    target_link_libraries(test_queue_jobs PRIVATE nlohmann_json::nlohmann_json)
    add_test(NAME reviewed_queue_job_validation COMMAND test_queue_jobs)

    add_executable(test_media_pipeline tests/cpp/test_media_pipeline.cpp)
    target_include_directories(test_media_pipeline PRIVATE src)
    add_test(NAME media_pipeline_stage_order COMMAND test_media_pipeline)

    add_executable(test_product_media tests/cpp/test_product_media.cpp)
    target_include_directories(test_product_media PRIVATE src)
    target_link_libraries(test_product_media PRIVATE FFmpeg::FFmpeg CURL::libcurl LibXml2::LibXml2 nlohmann_json::nlohmann_json)
    add_test(NAME product_gallery_staging COMMAND test_product_media)

    set(MEDIA_TEST_TARGETS
        test_audio_quality
        test_tts_adapter
        test_image_luma
        test_media_quality
        test_render_settings
        test_render_manifest
        test_queue_jobs
        test_media_pipeline
        test_product_media
    )
    foreach(test_target IN LISTS MEDIA_TEST_TARGETS)
        if(MSVC)
            target_compile_options(${test_target} PRIVATE /UNDEBUG)
        else()
            target_compile_options(${test_target} PRIVATE -UNDEBUG)
        endif()
    endforeach()
endif()

if(MSVC)
    target_compile_options(render_thai_video PRIVATE /O2 /W4 /arch:AVX2 /utf-8)
else()
    target_compile_options(render_thai_video PRIVATE -O3 -Wall -Wextra -Wpedantic)
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
        target_compile_options(render_thai_video PRIVATE -mavx2)
    endif()
endif()
